inline struct ecps_backend_t {

#define __ecps_client
#include "../prot.h"

  ecps_backend_t();
  ~ecps_backend_t() {
    should_stop_tcp_read.store(true);
    task_supervisor = {};
    task_restore = {};
    task_keep_alive = {};
    task_tcp_read = {};
    task_udp_listen = {};
    web_upload_task = {};
  }

  struct channel_create_awaiter {
    ecps_backend_t& backend;
    uint32_t request_id;

    channel_create_awaiter(ecps_backend_t& b, uint32_t id) : backend(b), request_id(id) {}

    bool await_ready() const noexcept {
      auto it = backend.pending_requests.find(request_id);
      return it != backend.pending_requests.end() && it->second.completed;
    }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      auto it = backend.pending_requests.find(request_id);
      if (it != backend.pending_requests.end()) {
        it->second.continuation = h;
      }
    }
    uint16_t await_resume() {
      auto it = backend.pending_requests.find(request_id);
      if (it != backend.pending_requests.end()) {
        uint16_t channel_id = it->second.channel_id;
        backend.pending_requests.erase(it);
        return channel_id;
      }
      throw std::runtime_error("Channel creation request not found");
    }
  };
  std::atomic<bool> should_stop_tcp_read{ false };

  fan::event::task_t tcp_read() {
    while (!should_stop_tcp_read.load()) {
      auto msg = co_await tcp_client.read<tcp::ProtocolBasePacket_t>();
      if (should_stop_tcp_read.load()) {
        co_return;
      }
      if (msg.status != 0 || msg->Command >= Protocol_S2C.size()) {
        mark_disconnected(msg.status != 0 ? "connection lost" : "invalid command");
        co_return;
      }
      last_rx = fan::event::now();
      if (auto handled = co_await ecps_expected((*Protocol_S2C.NA(msg->Command))(*this, msg.data)); !handled) {
        fan::print("Message processing error: " + handled.error());
      }
    }
  }
  fan::event::runv_t<uint32_t> tcp_write(int command, void* data, uint32_t len) {
    while (command != Protocol_C2S_t::KeyExchange && !tcp_secure_ready) {
      if (!connected) {
        fan::throw_error("not connected");
      }
      co_await fan::co_sleep(5);
    }
    static int id = 0;
    tcp::ProtocolBasePacket_t bp;
    bp.ID = id++;
    bp.Command = command;
    // header and body in one write: several coroutines send concurrently (auto-refresh,
    // gui actions, keep-alive), and two separate writes can interleave on the stream,
    // which desyncs the server's parser for the rest of the connection
    fan::network::buffer_t packet(sizeof(bp) + len);
    std::memcpy(packet.data(), &bp, sizeof(bp));
    if (len) {
      std::memcpy(packet.data() + sizeof(bp), data, len);
    }
    if (int status = co_await tcp_client.write_raw(std::move(packet)); status < 0) {
      fan::throw_error("tcp write failed");
    }
    co_return bp.ID;
  }
  template <typename T>
  fan::event::task_t udp_write(
    uint32_t ID,
    const T& Command,
    T CommandData,
    const void* data,
    uintptr_t size
  ) {
    uint8_t buffer[2048];
    auto BasePacket = (ProtocolUDP::BasePacket_t*)buffer;
    BasePacket->SessionID = session_id;
    BasePacket->ID = ID;
    BasePacket->Nonce = udp_crypto.send_nonce++;
    BasePacket->Command = Command;
    auto CommandDataPacket = (T*)&BasePacket[1];
    *CommandDataPacket = CommandData;
    auto RestPacket = (uint8_t*)CommandDataPacket + T::dss;
    __builtin_memcpy(RestPacket, data, size);
    uint16_t TotalSize = udp_crypto.seal(buffer, sizeof(ProtocolUDP::BasePacket_t), sizeof(ProtocolUDP::BasePacket_t) + T::dss + size, BasePacket->Nonce);
    if (!TotalSize) {
      co_return;
    }
    co_await udp_client.send(fan::network::buffer_t((uint8_t*)buffer, (uint8_t*)buffer + TotalSize), ip, port);
    //IO_ssize_t r = NET_sendto(&g_pile->UDP.udp, buffer, TotalSize, &g_pile->UDP.Address);
  }

  struct recovery_request_t {
    uint16_t sequence;
    uint16_t missing_count;
  };

  struct view_t {
    uint64_t frame_index = 0;
    // when the decoder has no picture to build on (watching started, a frame was lost), frames are held back until a
    // keyframe: a frame decoded without what it refers to comes out as blocks and smears. Since when it waits, 0 = not
    uint64_t m_KeyFrameWaitSince = 0;
    // a decoder reopened once already after a keyframe never came
    bool m_KeyFrameRetried = false;

    // frames back together from their packets, in order; lost packets are asked for again (see frame_assembler.h)
    frame_assembler_t assembler;
    // when each stamped frame is shown (network thread, beside the assembler)
    playout_t playout;
    std::function<void(std::vector<uint8_t>)> recovery_callback;

    struct {
      uint64_t Frame_Total;
      uint64_t Frame_Drop;
      uint64_t Packet_Total;
      uint64_t Packet_HeadDrop;
      uint64_t Packet_BodyDrop;
      uint64_t Frame_Corrected;
    } m_stats{};

    // the assembler's counts into m_stats, which the overlay shows. Frame_Drop also counts frames the decoder lost
    uint64_t m_AssemblerDropped = 0;
    // the stamps of the watched stream, for the log (copied from the assembler by the network thread): where the
    // sharer's frame times go when frames are not evened out
    struct stamp_stats_t {
      std::atomic<uint64_t> frames{0}, timed{0}, unstamped{0}, stamped_repairs{0}, repairs{0}, late_repairs{0}, late_repair_ns{0};
    } stamp_stats;
    void SyncStats() {
      auto& s = assembler.stats;
      m_stats.Frame_Drop += s.dropped - m_AssemblerDropped;
      m_AssemblerDropped = s.dropped;
      m_stats.Frame_Total = s.frames + s.dropped;
      m_stats.Packet_Total = s.packets;
      m_stats.Packet_HeadDrop = s.dropped_head;
      m_stats.Packet_BodyDrop = s.dropped_packets;
      m_stats.Frame_Corrected = s.recovered;
      auto& b = stamp_stats;
      b.frames.store(s.frames, std::memory_order_relaxed);
      b.timed.store(s.timed_frames, std::memory_order_relaxed);
      b.unstamped.store(s.unstamped_frames, std::memory_order_relaxed);
      b.stamped_repairs.store(s.stamped_repairs, std::memory_order_relaxed);
      b.repairs.store(s.repair_packets, std::memory_order_relaxed);
      b.late_repairs.store(s.late_repairs, std::memory_order_relaxed);
      b.late_repair_ns.store(s.late_repair_ns, std::memory_order_relaxed);
    }

    // the packets of a frame to send again, as the server's recovery request reads them
    void SendRecoveryRequest(uint16_t sequence, const std::vector<uint16_t>& missing) {
      if (!recovery_callback || missing.empty()) {
        return;
      }
      std::vector<uint8_t> request_data(sizeof(recovery_request_t) + missing.size() * sizeof(uint16_t));
      auto req = reinterpret_cast<recovery_request_t*>(request_data.data());
      req->sequence = sequence;
      req->missing_count = static_cast<uint16_t>(missing.size());
      std::memcpy(req + 1, missing.data(), missing.size() * sizeof(uint16_t));
      recovery_callback(std::move(request_data));
    }

    // hold: the frames until the keyframe are held back (the picture freezes). Not after a loss in a stream with
    // intra refresh: decoded on, the damage is painted over meanwhile
    void RequestKeyframe(const char* why, bool hold = true);

    // a whole frame from the assembler, on to the decoder
    void WriteFramePacket(const frame_assembler_t::frame_t& frame);
  }view;

  struct share_t {
    uint64_t frame_index = 0;

    // the last frames as they were sent, one flat buffer per frame so storing a packet allocates nothing
    struct sent_frame_t {
      uint16_t sequence = (uint16_t)-1;
      std::vector<uint8_t> data;
      std::vector<std::pair<uint32_t, uint16_t>> packets; // offset, size
    };
    std::array<sent_frame_t, 32> m_SentFrames;
    std::function<void(const std::vector<uint8_t>&)> resend_packet_callback;

    void StorePacketForRecovery(uint16_t sequence, uint16_t current,
      const void* data, size_t size) {
      auto& frame = m_SentFrames[sequence % m_SentFrames.size()];
      if (frame.sequence != sequence) {
        frame.sequence = sequence;
        frame.data.clear();
        frame.packets.clear();
      }
      if (frame.packets.size() <= current) {
        frame.packets.resize(current + 1);
      }
      frame.packets[current] = {(uint32_t)frame.data.size(), (uint16_t)size};
      frame.data.insert(frame.data.end(), (const uint8_t*)data, (const uint8_t*)data + size);
    }

    void ProcessRecoveryRequest(uint16_t sequence, const uint16_t* missing_indices,
      uint16_t missing_count) {
      auto& frame = m_SentFrames[sequence % m_SentFrames.size()];
      if (frame.sequence != sequence || !resend_packet_callback) {
        return;
      }
      for (uint16_t i = 0; i < missing_count; ++i) {
        uint16_t packet_index = missing_indices[i];
        if (packet_index < frame.packets.size() && frame.packets[packet_index].second) {
          auto begin = frame.data.begin() + frame.packets[packet_index].first;
          resend_packet_callback(std::vector<uint8_t>(begin, begin + frame.packets[packet_index].second));
        }
      }
    }



    struct m_NetworkFlow_t {
      struct FrameListNodeData_t {
#if set_VerboseProtocol_HoldStreamTimes == 1
        ScreenShare_StreamHeader_Head_t::_VerboseTime_t _VerboseTime;
#endif
        std::vector<uint8_t> vec;
        uintptr_t SentOffset;
        // repair packets sent after the frame's own (stream_fec_t)
        uintptr_t ParitySent = 0;
        // when the encoder gave it (fan::event::now), sent in the repair packets: viewers show the frames as evenly
        // spaced as they were made
        uint64_t MadeAt = 0;
        bool keyframe = false;
      };
#include <fan/memory/fan_bll_preset.h>
#define BLL_set_prefix FrameList
#define BLL_set_Language 1
#define BLL_set_Usage 1
#define BLL_set_AreWeInsideStruct 1
#define BLL_set_NodeDataType FrameListNodeData_t
#define BLL_set_CPP_CopyAtPointerChange 1
#include <BLL/BLL.h>
      FrameList_t FrameList;
      int64_t Bucket; /* in bit, negative = debt */
      uint64_t BucketSize; /* in bit */
      uint64_t TimerLastCallAt;
      uint64_t TimerCallCount;
    }m_NetworkFlow;
    std::timed_mutex frame_list_mutex;
    void CalculateNetworkFlowBucket();
  }share;

  // what the share thread reports, to tell a stalled capture or encoder from packets that never arrive
  std::atomic<uint64_t> stream_udp_packets{0};
  std::atomic<uint64_t> stream_udp_bytes{0};
  std::atomic<uint64_t> share_frames_encoded{0};
  // the same on the viewing side: packets that arrived, frames put back together, frames decoded
  std::atomic<uint64_t> view_udp_packets{0};
  std::atomic<uint64_t> view_udp_bytes{0};
  std::atomic<uint64_t> view_frames_assembled{0};
  std::atomic<uint64_t> view_frames_decoded{0};
  std::atomic<uint64_t> view_decode_failed{0};
  // frames that arrived whole but found the decode queue full (this computer decodes too slowly)
  std::atomic<uint64_t> view_queue_full{0};
  // the decoder needs a keyframe before it can show anything: set when watching starts and when a frame is lost,
  // cleared by the next keyframe. view_keyframe_waits counts the whole frames held back meanwhile
  std::atomic<bool> view_need_keyframe{true};
  // After an update, until the server knows whom we watch, it sends the channel's default: that could be the version
  // before this one, still sharing beside us. Its picture came up in the new window for a moment
  std::atomic<bool> view_not_chosen{false};
  // the watched sharer marks its frames as intra refresh (StreamHeadFlag::IntraRefresh)
  std::atomic<bool> view_intra_refresh{false};
  // this computer's encoder uses intra refresh: its frames get the mark
  std::atomic<bool> share_intra_refresh{false};
  // the shared picture's size while the graphics card's memory is full (ecps_encode.cpp follow_gpu_memory):
  // 100 = as chosen, 75 or 50 = that percent of it. Shown as a note over the stream view
  std::atomic<int> share_gpu_memory_percent{100};
  // Automatic bitrate (ecps_encode.cpp follow_quality): what the stream is sent at now, how hard the encoder has to
  // squeeze the picture (libav_encoder_t::compression, -1 unknown), and whether it stays bad with nothing left to give
  std::atomic<int> share_bitrate_now{0};
  std::atomic<float> share_compression{-1.f};
  std::atomic<bool> share_needs_bitrate{false};
  // Sharing: viewers that lose packets report it (ChannelFlag::LossReport, once a second while they lose), the
  // bitrate goes down for a while. scale is the part of the chosen bitrate sent now; it comes back up step by step
  // once the reports stop. Only loss that goes on (reports in two seconds in a row) lowers it: a one second burst
  // every 10-30 s came back just as often at half the bitrate (logs of v1.2.26), so it is not a too full line and
  // lowering only made the picture worse. Those bursts are counted and logged instead
  struct share_congestion_t {
    std::atomic<float> scale{1.f};
    std::atomic<uint64_t> last_report{0};   // fan::event::now time
    std::atomic<uint64_t> last_loss_second{0};
    std::atomic<uint64_t> last_cut{0};
    // next to nothing was sent in one of the last two seconds (a still screen, ecps_encode.cpp)
    std::atomic<bool> sending_little{false};
    std::atomic<uint32_t> bursts{0};        // single seconds of loss that did not lower the bitrate
    std::atomic<uint32_t> cuts{0};
    // when the watched stream last lost packets on the way here (fan::event::now time, 0 never): the same line and the
    // same server as the own share, and known seconds before a viewer's report of it gets through
    std::atomic<uint64_t> watched_loss{0};
    std::atomic<int> last_percent{0};
    // This side's own line is full: what is sent waits here instead of getting lost, no viewer can report that.
    // waiting is what is not out yet, limit how much may be. True: hold the rest of the video back for now
    std::atomic<bool> cut_here{false};
    uint64_t full_since = 0; // the network loop's alone
    bool line_full(std::size_t waiting, std::size_t limit) {
      uint64_t now = fan::event::now();
      if (waiting < limit / 2) {
        full_since = 0;
      }
      if (waiting < limit) {
        return false;
      }
      if (!full_since) {
        full_since = now;
      }
      // a keyframe fills it for a moment. One that doesn't empty is a line slower than the stream
      if (now - full_since > 400'000'000ull && now - last_cut.load(std::memory_order_relaxed) > 1'000'000'000ull) {
        last_cut.store(now, std::memory_order_relaxed);
        cut_here.store(true, std::memory_order_relaxed);
        scale.store(std::max(0.15f, scale.load(std::memory_order_relaxed) * 0.75f), std::memory_order_relaxed);
        cuts.fetch_add(1, std::memory_order_relaxed);
      }
      last_report.store(now, std::memory_order_relaxed);
      return true;
    }
    // The same line full further on, in the router: nothing waits here then, but each trip to the server takes longer, and
    // packets get lost once the router has no more room. Asked with each ping, once a second: three in a row far over
    // the usual one lower the bitrate, at most three times. The ping can have other reasons (a download, someone else on the line): when it
    // did not come down from that, the bitrate goes back up and the ping is not looked at for two minutes
    std::atomic<uint64_t> hold_until{0}; // not raised before this
    // A raised bitrate is an extra, it goes at the first sign: a trip far over the usual one, or two in a row over it.
    // Both are fan::event::now times, 0 never
    std::atomic<uint64_t> trip_long{0}, trip_full{0};
    int trips_long = 0; // in a row, the network loop's alone
    struct {
      double low = 0, low_before = 0; // the shortest of this minute and of the one before
      uint64_t minute_at = 0, checked_at = 0, ignored_until = 0;
      int high = 0, cuts = 0;
      double high_sum = 0, at_cut = 0, after_sum = 0;
      int after = 0;
      float scale_before = 1.f;
    } trip; // the network loop's alone
    void on_ping(double ms, bool sharing) {
      constexpr uint64_t second = 1'000'000'000ull;
      uint64_t now = fan::event::now();
      auto& t = trip;
      if (now - t.minute_at > 60 * second) {
        t.low_before = t.low;
        t.low = 0;
        t.minute_at = now;
      }
      t.low = t.low > 0 ? std::min(t.low, ms) : ms;
      double usual = t.low_before > 0 ? std::min(t.low, t.low_before) : t.low;
      if (ms - usual > 35) {
        trip_long.store(now, std::memory_order_relaxed);
        if (++trips_long >= 2 || ms - usual > 100) {
          trip_full.store(now, std::memory_order_relaxed);
        }
      }
      else {
        trips_long = 0;
      }
      if (!sharing || sending_little.load(std::memory_order_relaxed)) {
        t.high = t.cuts = 0;
        t.high_sum = t.at_cut = 0;
        return;
      }
      // did the last cut help? The router first has to get rid of what it holds: looked at from the second one on
      if (t.at_cut > 0) {
        if (++t.after >= 3) {
          t.after_sum += ms;
        }
        if (t.after < 5) {
          return;
        }
        double over = t.after_sum / 3 - usual;
        bool helped = over < (t.at_cut - usual) * 0.6;
        t.at_cut = 0;
        if (over <= 35) {
          t.cuts = 0;
        }
        else if (!helped && ++t.cuts >= 3) {
          t.cuts = 0;
          t.ignored_until = now + 120 * second;
          hold_until.store(0, std::memory_order_relaxed);
          scale.store(std::max(scale.load(std::memory_order_relaxed), t.scale_before), std::memory_order_relaxed);
          return;
        }
      }
      if (ms - usual <= 35 || now < t.ignored_until) {
        t.high = 0;
        t.high_sum = 0;
        return;
      }
      t.high_sum += ms;
      if (++t.high < 3 || now - last_cut.load(std::memory_order_relaxed) < 3 * second) {
        return;
      }
      t.at_cut = t.high_sum / t.high;
      t.high = t.after = 0;
      t.high_sum = t.after_sum = 0;
      float before = scale.load(std::memory_order_relaxed);
      if (t.cuts == 0) {
        t.scale_before = before;
      }
      last_cut.store(now, std::memory_order_relaxed);
      last_report.store(now, std::memory_order_relaxed);
      hold_until.store(now + 30 * second, std::memory_order_relaxed);
      cut_here.store(true, std::memory_order_relaxed);
      scale.store(std::min(before, std::max(0.4f, before * (t.cuts ? 0.75f : 0.85f))), std::memory_order_relaxed);
      this->cuts.fetch_add(1, std::memory_order_relaxed);
    }
    void on_report(int percent) {
      uint64_t now = fan::event::now();
      last_report.store(now, std::memory_order_relaxed);
      last_percent.store(std::max(percent, now - last_loss_second.load(std::memory_order_relaxed) < 700'000'000ull ?
        last_percent.load(std::memory_order_relaxed) : 0), std::memory_order_relaxed);
      // every viewer reports: the reports within 700 ms are the same second of loss
      uint64_t previous = last_loss_second.load(std::memory_order_relaxed);
      if (now - previous < 700'000'000ull) {
        return;
      }
      last_loss_second.store(now, std::memory_order_relaxed);
      if (now - previous > 2'500'000'000ull) {
        bursts.fetch_add(1, std::memory_order_relaxed);
        return;
      }
      // a still screen sends few packets: a handful lost read as 28%, and the bitrate went down though the line was
      // nearly empty. Going back into the game then began with a bad picture
      if (sending_little.load(std::memory_order_relaxed)) {
        bursts.fetch_add(1, std::memory_order_relaxed);
        return;
      }
      // what was already on its way is still lost and reported after a cut: counted again, one loss took the bitrate
      // from 25.9 to 11.7 Mb/s in two seconds. A loss that really goes on cuts again after this
      if (now - last_cut.load(std::memory_order_relaxed) < 2'500'000'000ull) {
        return;
      }
      last_cut.store(now, std::memory_order_relaxed);
      cut_here.store(false, std::memory_order_relaxed);
      float factor = percent >= 10 ? 0.6f : percent >= 4 ? 0.75f : 0.85f;
      scale.store(std::max(0.25f, scale.load(std::memory_order_relaxed) * factor), std::memory_order_relaxed);
      cuts.fetch_add(1, std::memory_order_relaxed);
    }
  } share_congestion;
  std::atomic<uint64_t> view_keyframe_waits{0};
  // how long the watched frames wait to come out evenly (playout_t's margin), -1 when the sharer doesn't stamp them
  std::atomic<float> view_playout_ms{-1.f};
  // stamped frames that came, for the log: none in its 30 s means the sharer doesn't stamp them
  std::atomic<uint64_t> view_timed_frames{0};
  // a keyframe wait timed out: the decode thread opens the decoder again on its next frame
  std::atomic<bool> view_decoder_reopen{false};
  // when the last own frame went to the decoder for "Preview own stream", 0 never (fan::event::now time)
  std::atomic<uint64_t> own_preview_pushed_at{0};

  // one repair packet of the frame being sent (stream_fec_t): group parity_index of parity_count, the XOR of its packets
  fan::event::runv_t<bool> write_stream_parity(uint16_t parity_index, uint16_t parity_count, uint16_t possible, bool keyframe,
    const std::vector<uint8_t>& frame, uint64_t made_at) {
    uint8_t buffer[sizeof(ScreenShare_StreamHeader_Body_t) + sizeof(stream_fec_t::header_t) + stream_fec_t::packet_bytes +
      sizeof(uint64_t)] {};
    auto Body = (ScreenShare_StreamHeader_Body_t*)buffer;
    Body->SetSequence(share.frame_index);
    Body->SetCurrent(possible + parity_index);
    stream_fec_t::header_t header {};
    header.magic = stream_fec_t::magic;
    header.flags = (keyframe ? stream_fec_t::flag_keyframe : 0) | stream_fec_t::flag_timestamp;
    header.parity_count = parity_count;
    header.packet_count = possible;
    header.frame_bytes = (uint32_t)frame.size();
    std::memcpy(&Body[1], &header, sizeof(header));
    uint8_t* parity = buffer + sizeof(ScreenShare_StreamHeader_Body_t) + sizeof(header);
    std::memcpy(parity + stream_fec_t::packet_bytes, &made_at, sizeof(made_at));
    for (uint32_t i = parity_index; i < possible; i += parity_count) {
      const uint8_t* in = frame.data() + (size_t)i * stream_fec_t::packet_bytes;
      size_t length = stream_fec_t::packet_length(i, possible, frame.size());
      for (size_t b = 0; b < length; ++b) {
        parity[b] ^= in[b];
      }
    }
    auto* channel = streaming_channel();
    if (!channel) {
      co_return 1;
    }
    ProtocolUDP::C2S_t::Channel_ScreenShare_Host_StreamData_t rest;
    rest.ChannelID = channel->channel_id;
    rest.ChannelSessionID = channel->session_id;
    co_await udp_write(0, ProtocolUDP::C2S_t::Channel_ScreenShare_Host_StreamData, rest, buffer, sizeof(buffer));
    stream_udp_packets.fetch_add(1, std::memory_order_relaxed);
    stream_udp_bytes.fetch_add(sizeof(buffer), std::memory_order_relaxed);
    co_return 0;
  }

  fan::event::runv_t<bool> write_stream(
    uint16_t Current,
    uint16_t Possible,
    uint8_t Flag,
    void* Data,
    uintptr_t DataSize
  ) {
    uint8_t buffer[sizeof(ScreenShare_StreamHeader_Head_t) + 0x400];

    auto Body = (ScreenShare_StreamHeader_Body_t*)buffer;
    Body->SetSequence(share.frame_index);
    Body->SetCurrent(Current);

    void* DataWillBeAt;
    if (Current == 0) {
      auto Head = (ScreenShare_StreamHeader_Head_t*)buffer;
      Head->SetPossible(Possible);
      Head->SetFlag(Flag);
      DataWillBeAt = (void*)&Head[1];
    }
    else {
      DataWillBeAt = (void*)&Body[1];
    }

    uintptr_t BufferSize = (uintptr_t)DataWillBeAt - (uintptr_t)buffer + DataSize;
    __builtin_memcpy(DataWillBeAt, Data, DataSize);

    auto* channel = streaming_channel();
    if (!channel) {
      co_return 1;
    }
    share.StorePacketForRecovery(share.frame_index & 0xfff, Current, buffer, BufferSize);

    ProtocolUDP::C2S_t::Channel_ScreenShare_Host_StreamData_t rest;
    rest.ChannelID = channel->channel_id;
    rest.ChannelSessionID = channel->session_id;

  #if ecps_debug_prints >= 1
    {
      // once per channel, to compare with what the server says about who hosts it
      static uint32_t reported_channel = (uint32_t)-1;
      if (reported_channel != (uint32_t)rest.ChannelID.i) {
        reported_channel = (uint32_t)rest.ChannelID.i;
        fan::print("share: sending video as session", (uint64_t)session_id.i, "in channel", (uint64_t)rest.ChannelID.i,
          "channel session", (uint64_t)rest.ChannelSessionID.i);
      }
    }
  #endif

    co_await udp_write(0, ProtocolUDP::C2S_t::Channel_ScreenShare_Host_StreamData, rest, buffer, BufferSize);
    stream_udp_packets.fetch_add(1, std::memory_order_relaxed);
    stream_udp_bytes.fetch_add(BufferSize, std::memory_order_relaxed);
#if ecps_debug_prints >= 4
    static std::atomic<uint64_t> total_udp_packets_sent{ 0 };
    printf("UDP_SEND: seq=%u, pkt=%u/%u, size=%zu, total_sent=%llu\n",
      share.frame_index, Current, Possible, BufferSize,
      total_udp_packets_sent.fetch_add(1));
#endif
    co_return 0;
  }

  fan::event::task_t write_audio(const std::vector<uint8_t>& packet) {
    if (auto* channel = streaming_channel()) {
      ProtocolUDP::C2S_t::Channel_ScreenShare_Host_AudioData_t rest;
      rest.ChannelID = channel->channel_id;
      rest.ChannelSessionID = channel->session_id;
      co_await udp_write(0, ProtocolUDP::C2S_t::Channel_ScreenShare_Host_AudioData, rest, packet.data(), packet.size());
    }
  }

  fan::event::runv_t<bool> connect(const std::string& ip, uint16_t port) {
    // chat is kept by channel id, and every server numbers its channels from the start: another server's channel 2
    // would show this one's messages. A reconnect to the same server keeps them (its history repeats them anyway)
    if (ip != this->ip || port != this->port) {
      std::lock_guard<std::mutex> lock(chat_mutex);
      chat_messages.clear();
      chat_channels.clear();
      chat_live.clear();
      chat_revision.fetch_add(1);
      lost_at_ns.store(0); // another server: nothing of the last one stays on screen
    }
    this->ip = ip;
    this->port = port;

    connected = false;
    tcp_secure_ready = false;
    forget_link_answer();
    should_stop_tcp_read.store(true);
    task_tcp_read = {};
    task_udp_listen = {};

    pending_requests.clear();
    channel_info.clear();
    available_channels.clear();
    channel_sessions.clear();
    arrivals.clear();
    channel_list_received = false;
    session_id = {};
    // the new server says again whether it is a newer one; until then the saved name is not asked for
    server_new = false;
    profile_reset();
    {
      // the new connection has to ask for the drawings again
      std::lock_guard<std::mutex> lock(draw_mutex);
      draw_channels.clear();
      draw_strokes.clear();
    }
    udp_crypto = {};

    if (!task_supervisor.valid()) {
      task_supervisor = supervise();
    }
    tcp_client.reset();
    if (int connect_status = co_await tcp_client.connect(ip, port); connect_status != 0) {
      co_return false;
    }

    should_stop_tcp_read.store(false);

    // udp read
    task_udp_listen = udp_client.listen(
      fan::network::listen_address_t{ this->ip, this->port },
      [this, ip, port](const fan::network::udp_t& udp, const fan::network::udp_datagram_t& datagram) -> fan::event::task_t {

        uint8_t packet[2048];
        auto size = datagram.data.size();
        if (size < sizeof(udp::BasePacket_t) || size > sizeof(packet)) {
          co_return;
        }
        __builtin_memcpy(packet, datagram.data.data(), size);

        udp::BasePacket_t bp = *(udp::BasePacket_t*)packet;
        if (bp.SessionID != session_id) {
          co_return;
        }
        size = udp_crypto.open(packet, sizeof(bp), size, bp.Nonce);
        if (!size) {
          co_return;
        }

        if (bp.Command == ProtocolUDP::S2C_t::KeepAlive) {
          if (sizeof(bp) != size) {
            fan::print("size is not same as sizeof expected arrival");
          }
        #if ecps_debug_prints >= 2
          fan::print("udp keep alive came");
        #endif
          if (keepalive_sent_time > 0) {
            uint64_t now = fan::event::now();
            ping_ms = (now - keepalive_sent_time) / 1000000.0;
            keepalive_sent_time = 0;
            share_congestion.on_ping(ping_ms, streaming_channel() != nullptr);
          }
        }
        else if (bp.Command == ProtocolUDP::S2C_t::Channel_ScreenShare_View_StreamData) {
          uintptr_t relative_size = size - sizeof(bp);
          auto command_data = (ProtocolUDP::S2C_t::Channel_ScreenShare_View_StreamData_t*)&(((udp::BasePacket_t*)packet)[1]);
          if (relative_size < sizeof(*command_data)) {
            co_return;
          }
          relative_size -= sizeof(*command_data);
          if (view_not_chosen.load(std::memory_order_relaxed)) {
            co_return;
          }
          set_channel_viewing(command_data->ChannelID, true);
          view_udp_packets.fetch_add(1, std::memory_order_relaxed);
          view_udp_bytes.fetch_add(relative_size, std::memory_order_relaxed);

          if (relative_size < sizeof(ScreenShare_StreamHeader_Body_t)) {
            co_return;
          }

          auto stream_data = (uint8_t*)&command_data[1];
          auto body = (ScreenShare_StreamHeader_Body_t*)stream_data;

          // another streamer is being watched now, its numbering has nothing to do with the old one's
          if (view_resync.exchange(false)) {
            ecps_flick("watch changed: the frames being put together are dropped, starting over");
            view.assembler.reset();
            view.playout.reset();
          }

          frame_assembler_t::packet_t p;
          p.sequence = body->GetSequence();
          p.index = body->GetCurrent();
          std::size_t header_size = sizeof(ScreenShare_StreamHeader_Body_t);
          // a repair packet: past the frame's own packets, longer than a full one, its header first
          if (p.index != 0 && relative_size - header_size > frame_assembler_t::packet_bytes &&
            stream_data[header_size] == stream_fec_t::magic) {
            p.parity = true;
          }
          if (p.index == 0) {
            if (relative_size < sizeof(ScreenShare_StreamHeader_Head_t)) {
              co_return;
            }
            auto head = (ScreenShare_StreamHeader_Head_t*)stream_data;
            p.head = true;
            p.possible = head->GetPossible();
            p.keyframe = (head->GetFlag() & ProtocolChannel::ScreenShare::StreamHeadFlag::KeyFrame) != 0;
            view_intra_refresh.store((head->GetFlag() & ProtocolChannel::ScreenShare::StreamHeadFlag::IntraRefresh) != 0,
              std::memory_order_relaxed);
            header_size = sizeof(ScreenShare_StreamHeader_Head_t);
          }
          // waiting for a keyframe and this frame is not one: ask at its first packet, not once all of it is here
          if (p.head && !p.keyframe && view_need_keyframe.load(std::memory_order_relaxed)) {
            view.RequestKeyframe("still waiting for a keyframe, a new frame started");
          }
        #if ecps_flicker_debug
          // packets of two sharers mixed (a switch with packets still on the way, or the server sending another
          // one) show as frame numbers that jump back or far ahead
          if (p.head) {
            static std::uint16_t last_head = 0;
            static bool have_last = false;
            std::int16_t step = (std::int16_t)(std::uint16_t)(p.sequence - last_head);
            // frame numbers wrap at 4096: 4095 to 0 is the next frame, not a jump
            step = (std::int16_t)(((std::uint16_t)(p.sequence - last_head) + 2048) % 4096) - 2048;
            if (have_last && (step <= 0 || step > 30)) {
              ecps_flick("frame number jumped from {} to {} ({}): two streams mixed, a restart, or a long gap",
                last_head, p.sequence, (int)step);
            }
            // only keyframes that were waited for: the regular ones every few seconds only fill the log
            if (p.keyframe && view_need_keyframe.load(std::memory_order_relaxed)) {
              ecps_flick("keyframe {} arriving", p.sequence);
            }
            last_head = p.sequence;
            have_last = true;
          }
        #endif
          p.data = stream_data + header_size;
          p.size = relative_size - header_size;
          view.assembler.set_rtt_ms(ping_ms);
          auto restarts = view.assembler.stats.restarts;
          view.assembler.on_packet(p, fan::event::now());
          if (view.assembler.stats.restarts != restarts) {
            view.playout.reset(); // another stream: its times are another computer's
          }
          view.SyncStats();
        }
        else if (bp.Command == ProtocolUDP::S2C_t::Channel_ScreenShare_View_AudioData) {
          uintptr_t offset = sizeof(bp) + sizeof(ProtocolUDP::S2C_t::Channel_ScreenShare_View_AudioData_t);
          if (size < offset + sizeof(ScreenShare_AudioHeader_t)) {
            co_return;
          }
          auto command_data = (ProtocolUDP::S2C_t::Channel_ScreenShare_View_AudioData_t*)&packet[sizeof(bp)];
          if (audio_cb && is_channel_joined(command_data->ChannelID)) {
            audio_cb(&packet[offset], size - offset);
          }
        }
        else if (bp.Command == ProtocolUDP::S2C_t::Channel_Voice_Data) {
          uintptr_t offset = sizeof(bp) + sizeof(ProtocolUDP::S2C_t::Channel_Voice_Data_t);
          if (size <= offset + sizeof(ScreenShare_AudioHeader_t)) {
            co_return;
          }
          auto command_data = (ProtocolUDP::S2C_t::Channel_Voice_Data_t*)&packet[sizeof(bp)];
          if (voice_cb) {
            voice_cb(command_data->ChannelID, (std::uint32_t)command_data->SessionID.i, &packet[offset], size - offset);
          }
        }
        else if (bp.Command == ProtocolUDP::S2C_t::Channel_Voice_Feedback) {
          if (size < sizeof(bp) + sizeof(ProtocolUDP::S2C_t::Channel_Voice_Feedback_t)) {
            co_return;
          }
          auto command_data = (ProtocolUDP::S2C_t::Channel_Voice_Feedback_t*)&packet[sizeof(bp)];
          if (voice_feedback_cb && command_data->Count <= 16) {
            voice_feedback_cb(command_data->ChannelID, (std::uint32_t)command_data->Source.i, command_data->Loss,
              command_data->Missing, command_data->Count);
          }
        }
        else if (bp.Command == ProtocolUDP::S2C_t::Channel_ScreenShare_RecoveryRequest) {
          uintptr_t offset = sizeof(bp) + sizeof(ProtocolUDP::S2C_t::Channel_ScreenShare_RecoveryRequest_t);
          if (size < offset + sizeof(recovery_request_t)) {
            co_return;
          }
          auto req = (recovery_request_t*)&packet[offset];
          if (size < offset + sizeof(recovery_request_t) + req->missing_count * sizeof(uint16_t)) {
            co_return;
          }
          share.ProcessRecoveryRequest(req->sequence, (const uint16_t*)(req + 1), req->missing_count);
        }
        else {
          fan::print("unprocessed udp data came");
        }
        co_return;
      }
    );

    connected = true;
    fan::print("connected to the server");
    last_rx = fan::event::now();
    task_tcp_read = tcp_read();
    if (!fan::network::crypto::x25519_keygen(handshake_private, handshake_public)) {
      mark_disconnected("key exchange send failed");
      co_return false;
    }
    Protocol_C2S_t::KeyExchange_t rest;
    __builtin_memcpy(rest.ClientPublic, handshake_public.data(), handshake_public.size());
    if (auto sent = co_await ecps_expected(tcp_write(Protocol_C2S_t::KeyExchange, &rest, sizeof(rest))); !sent) {
      mark_disconnected("key exchange send failed");
      co_return false;
    }
    co_return true;
  }
  void mark_disconnected(const char* reason) {
    if (!connected) {
      return;
    }
    // the channels we were in, joined again once the connection is back (connect() forgets them): without this only
    // a "Join automatically" channel came back, the rest needed a restart
    {
      std::lock_guard<std::mutex> lock(rejoin_mutex);
      // sharing: started again into the same channel once it is back (a server update restarts the server)
      if (auto* sharing = streaming_channel()) {
        for (const auto& channel : available_channels) {
          if (channel.channel_id.i == sharing->channel_id.i && !channel.name.empty()) {
            reshare_after_reconnect = channel.name;
            share_comes_back.store(true);
            reshare_own = sharing->is_own;
          }
        }
      }
      for (const auto& joined : channel_info) {
        if (joined.is_own) {
          // our own: the server keeps it over a restart, without us in it a link to it led to nobody
          for (const auto& channel : available_channels) {
            if (channel.channel_id.i == joined.channel_id.i) {
              own_after_reconnect = channel.name;
            }
          }
          continue;
        }
        for (const auto& channel : available_channels) {
          if (channel.channel_id.i == joined.channel_id.i && !channel.name.empty() &&
            std::find(rejoin_after_reconnect.begin(), rejoin_after_reconnect.end(), channel.name) == rejoin_after_reconnect.end()) {
            rejoin_after_reconnect.push_back(channel.name);
          }
        }
      }
    }
    lost_in_channel = !channel_info.empty();
    lost_at_ns.store(fan::event::now());
    lost_sound_due = true;
    notify_sounds.quiet_people(std::chrono::seconds(6)); // everyone comes back at the same time
    connected = false;
    tcp_secure_ready = false;
    forget_link_answer();
    should_stop_tcp_read.store(true);
    session_id = {};
    joins_on_the_way.clear();
    udp_crypto = {};
    server_new = false;
    username_retry_at = 0;
    username_retries = 0;
    voice_joined.store(false);
    connection_serial.fetch_add(1);
    last_voice_send_ns.store(0);
    {
      std::lock_guard<std::mutex> lock(voice_mutex);
      voice_members.clear();
    }
    {
      std::lock_guard<std::mutex> lock(username_mutex);
      my_username.clear();
    }
    fail_active_file_transfers("connection to the server was lost");
    fan::print("disconnected from server:", reason);
  }
  // the new version takes over this one's session: the server is let go of, and not connected to again
  bool left_for_good = false;
  void leave_for_good() {
    left_for_good = true;
    mark_disconnected("the new version goes on");
    tcp_client.reset();
  }
  // A server that updates is back in a tenth of a second, and so are we: the window shows its last picture until then
  // (wait_for_comeback), the stream stays on screen a little longer, and the sound of a lost connection waits too
  std::atomic<std::uint64_t> lost_at_ns {0};
  std::atomic<bool> lost_in_channel {false};
  bool lost_sound_due = false;
  static constexpr std::uint64_t comeback_ns = 3'000'000'000;
  std::uint64_t since_lost_ns() const {
    std::uint64_t lost = lost_at_ns.load();
    return lost ? fan::event::now() - lost : ~0ull;
  }
  bool coming_back() const { return since_lost_ns() < comeback_ns; }

  fan::event::task_t supervise() {
    constexpr std::uint32_t first_backoff_ms = 50;
    std::uint32_t backoff_ms = first_backoff_ms;
    while (true) {
      // in pieces: a connection lost right after a keep alive waited for the rest of the second before it was tried again
      bool was_connected = connected;
      for (std::uint32_t waited = 0; waited < (was_connected ? 1000 : backoff_ms) && connected == was_connected; waited += 25) {
        co_await fan::co_sleep(25);
      }
      if (left_for_good) {
        co_return;
      }
      if (lost_sound_due && !connected && !coming_back()) {
        lost_sound_due = false;
        notify_sounds.request(notify_sounds_t::disconnect);
      }
      if (connected) {
        if (fan::event::now() - last_rx > tcp_timeout_ns) {
          mark_disconnected("timed out");
          continue;
        }
        task_keep_alive = send_keep_alive();
        // the saved name was taken, most likely by this client's own session from before a reconnect that the
        // server hasn't let go of yet: asked again until it is free
        if (username_retry_at != 0 && fan::event::now() >= username_retry_at) {
          username_retry_at = 0;
          task_username_retry = send_set_username(desired_username);
        }
        continue;
      }
      if (!co_await connect(ip, port)) {
        backoff_ms = std::min(backoff_ms * 2, 8000u);
        continue;
      }
      backoff_ms = first_backoff_ms;
      lost_sound_due = false;
      // never connected before (the server was away when the program started): there is no time to tell
      fan::print(lost_at_ns.load() ? "reconnected to" : "connected to", ip + ":" + std::to_string(port),
        lost_at_ns.load() ? "after " + std::to_string(since_lost_ns() / 1'000'000) + " ms" : std::string("once it answered"));
      task_restore = restore();
    }
  }
  fan::event::task_t send_keep_alive() {
    if (!tcp_secure_ready) {
      co_return;
    }
    if (auto sent = co_await ecps_expected(tcp_write(Protocol_C2S_t::KeepAlive, 0, 0)); !sent) {
      mark_disconnected("keep alive write failed");
      co_return;
    }
    keepalive_sent_time = fan::event::now();
    if (auto sent = co_await ecps_expected(udp_write(0, ProtocolUDP::C2S_t::KeepAlive, {}, 0, 0)); !sent) {
      mark_disconnected("keep alive write failed");
      co_return;
    }
    co_await send_author_key();
    co_await send_stream_link();
  }

  // ---- stream link ----
  // One link at a time, to our stream in one channel: who opens it in a browser gets into that channel without its
  // password and watches us. The key is made here and kept in the config with the channel it is for. The server is told
  // with the keep alives and keeps the link while we are away, an older one only while we are in the channel. One from
  // before links never answers
  struct stream_link_t {
    std::string where; // password_key of its channel, empty without a link
    std::array<std::uint8_t, Protocol::LinkKeySize> key {};
  };
  mutable std::mutex link_mutex;
  stream_link_t link;
  bool link_answered = false;
  std::string link_address;
  std::uint32_t link_channel = (std::uint32_t)-1;
  std::function<void()> link_changed; // saves it
  bool has_stream_link(Protocol_ChannelID_t channel_id) const {
    std::string where = password_key(channel_name_of(channel_id));
    std::lock_guard<std::mutex> lock(link_mutex);
    return !link.where.empty() && link.where == where;
  }
  void make_stream_link(Protocol_ChannelID_t channel_id) {
    std::string name = channel_name_of(channel_id);
    if (name.empty()) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(link_mutex);
      link.where = password_key(name);
      // the system's random source
      std::random_device device;
      for (auto& byte : link.key) {
        byte = (std::uint8_t)device();
      }
      link_answered = false;
      link_channel = (std::uint32_t)channel_id.i;
    }
    link_changed();
  }
  // this server said it has no web page: a link to it can't be made. Known once a link was asked for, forgotten with the
  // connection
  std::atomic<bool> link_has_no_page {false};
  void forget_link_answer() {
    std::lock_guard<std::mutex> lock(link_mutex);
    link_answered = false;
    link_has_no_page = false;
  }
  void on_stream_link(bool on, std::string address) {
    std::lock_guard<std::mutex> lock(link_mutex);
    link_answered = on;
    if (on) {
      link_has_no_page = address.empty();
    }
    link_address = std::move(address);
  }
  // nullopt until the server answered, empty when it has no web page
  std::optional<std::string> stream_link_text() const {
    std::lock_guard<std::mutex> lock(link_mutex);
    if (!link_answered || link.where.empty()) {
      return std::nullopt;
    }
    if (link_address.empty()) {
      return std::string();
    }
    // after a #: a browser keeps that part to itself, it is in no server's log
    std::string out = link_address + "/#s=";
    for (auto byte : link.key) {
      out += "0123456789abcdef"[byte >> 4];
      out += "0123456789abcdef"[byte & 15];
    }
    return out;
  }
  fan::event::task_t send_stream_link() {
    ProtocolUDP::C2S_t::Channel_Link_Set_t rest;
    std::memset(&rest, 0, sizeof(rest));
    bool found = false, renamed = false;
    if (session_id.i == 0) {
      co_return;
    }
    {
      std::lock_guard<std::mutex> lock(link_mutex);
      if (link.where.empty()) {
        co_return;
      }
      for (const auto& channel : channel_info) {
        std::string name = channel_name_of(channel.channel_id);
        if (!channel.join_confirmed || name.empty()) {
          continue;
        }
        std::string where = password_key(name);
        // the link follows its channel when that is renamed
        if (where != link.where && link_channel != (std::uint32_t)channel.channel_id.i) {
          continue;
        }
        renamed = where != link.where;
        link.where = where;
        link_channel = (std::uint32_t)channel.channel_id.i;
        rest.ChannelID = channel.channel_id;
        rest.ChannelSessionID = channel.session_id;
        rest.On = 1;
        std::memcpy(rest.Key, link.key.data(), sizeof(rest.Key));
        found = true;
        break;
      }
    }
    if (renamed) {
      link_changed();
    }
    if (found) {
      co_await udp_write(0, ProtocolUDP::C2S_t::Channel_Link_Set, rest, nullptr, 0);
    }
  }
  // the link is dead from now on and those who came by it are sent out. Over udp: said a few times
  fan::event::task_t end_stream_link(Protocol_ChannelID_t channel_id) {
    {
      std::lock_guard<std::mutex> lock(link_mutex);
      link = {};
      link_answered = false;
      link_channel = (std::uint32_t)-1;
    }
    link_changed();
    for (int i = 0; i < 4; ++i) {
      auto* channel = find_channel(channel_id);
      if (!channel || has_stream_link(channel_id)) {
        co_return; // a new link was made meanwhile
      }
      ProtocolUDP::C2S_t::Channel_Link_Set_t rest;
      std::memset(&rest, 0, sizeof(rest));
      rest.ChannelID = channel_id;
      rest.ChannelSessionID = channel->session_id;
      co_await udp_write(0, ProtocolUDP::C2S_t::Channel_Link_Set, rest, nullptr, 0);
      co_await fan::co_sleep(300);
    }
  }

  // ---- someone else's stream link ----
  // The program was started with one ("ecps <link>", the web page passes its own): after every login it gets us into
  // its channel, without the password, and its maker's stream is the one watched
  struct opened_link_t {
    std::optional<std::array<std::uint8_t, Protocol::LinkKeySize>> key;
    std::uint32_t request_id = (std::uint32_t)-1;
    std::uint32_t streamer = 0; // the session of its maker, 0 until the server said it
    bool select = false; // the gui goes to its channel, once
    Protocol_ChannelID_t channel_id = 0;
  } opened_link; // under link_mutex
  std::atomic<bool> link_inactive {false}; // the server knows no such link: it was ended, or is too old
  // the server to connect to at the start instead of the saved one: "ecps --server=ip:port"
  std::string start_server;

  bool open_stream_link(std::string_view text) {
    std::size_t at = text.rfind("#s=");
    if (at == std::string_view::npos || text.size() - at - 3 != Protocol::LinkKeySize * 2) {
      return false;
    }
    std::array<std::uint8_t, Protocol::LinkKeySize> key;
    for (std::size_t i = 0; i < key.size(); ++i) {
      const char* digits = text.data() + at + 3 + i * 2;
      if (auto [end, error] = std::from_chars(digits, digits + 2, key[i], 16); error != std::errc() || end != digits + 2) {
        return false;
      }
    }
    std::lock_guard<std::mutex> lock(link_mutex);
    opened_link = {};
    opened_link.key = key;
    return true;
  }
  bool came_by_link() const {
    std::lock_guard<std::mutex> lock(link_mutex);
    return opened_link.key.has_value();
  }
  std::uint32_t link_streamer() const {
    std::lock_guard<std::mutex> lock(link_mutex);
    return opened_link.streamer;
  }
  void forget_opened_link() {
    std::lock_guard<std::mutex> lock(link_mutex);
    opened_link = {};
  }
  // the channel to go to, once
  std::optional<Protocol_ChannelID_t> take_link_channel() {
    std::lock_guard<std::mutex> lock(link_mutex);
    if (!std::exchange(opened_link.select, false)) {
      return std::nullopt;
    }
    return opened_link.channel_id;
  }
  fan::event::task_t join_opened_link() {
    Protocol_C2S_t::JoinChannelLink_t rest;
    {
      std::lock_guard<std::mutex> lock(link_mutex);
      if (!opened_link.key) {
        co_return;
      }
      std::memcpy(rest.Key, opened_link.key->data(), sizeof(rest.Key));
      opened_link.streamer = 0;
    }
    link_inactive = false;
    std::uint32_t id = co_await tcp_write(Protocol_C2S_t::JoinChannelLink, &rest, sizeof(rest));
    std::lock_guard<std::mutex> lock(link_mutex);
    opened_link.request_id = id;
  }
  // the server's answer to it: true when this was one
  bool on_link_joined(std::uint32_t request_id, Protocol_ChannelID_t channel_id) {
    {
      std::lock_guard<std::mutex> lock(link_mutex);
      if (!opened_link.key || opened_link.request_id != request_id || find_channel(channel_id)) {
        return false;
      }
      opened_link.channel_id = channel_id;
      opened_link.select = true;
    }
    channel_info_t ci;
    ci.join_request_id = request_id;
    channel_added(channel_id, std::move(ci));
    did_just_join = true;
    return true;
  }

  // ---- who wrote a chat message, over sessions ----
  // a secret of this install (config "author_key"): the server keeps a hash of it with each message sent, so the
  // messages stay ours to edit and delete after a restart, an update or a reconnect. Over udp with every keep
  // alive, an older server ignores it
  std::array<std::uint8_t, 32> author_key {};
  bool has_author_key = false;
  fan::event::task_t send_author_key() {
    if (!has_author_key || session_id.i == 0) {
      co_return;
    }
    ProtocolUDP::C2S_t::Session_AuthorKey_t rest;
    std::memcpy(rest.Key, author_key.data(), sizeof(rest.Key));
    co_await udp_write(0, ProtocolUDP::C2S_t::Session_AuthorKey, rest, nullptr, 0);
  }
  // the messages this install wrote, as "channel|id|time", so they show as ours in a later session too. Saved in
  // the config, the oldest go past own_chat_max
  static constexpr std::size_t own_chat_max = 2000;
  mutable std::mutex own_chat_mutex;
  std::deque<std::string> own_chat;
  std::unordered_set<std::string> own_chat_set; // the same, to look up
  std::function<void()> own_chat_changed;
  std::string own_chat_key(Protocol_ChannelID_t channel_id, std::uint32_t id, std::int64_t time) const {
    return channel_name_of(channel_id) + "|" + std::to_string(id) + "|" + std::to_string(time);
  }
  void remember_own_chat(Protocol_ChannelID_t channel_id, std::uint32_t id, std::int64_t time) {
    std::string key = own_chat_key(channel_id, id, time);
    {
      std::lock_guard<std::mutex> lock(own_chat_mutex);
      if (!own_chat_set.insert(key).second) {
        return;
      }
      own_chat.push_back(std::move(key));
      while (own_chat.size() > own_chat_max) {
        own_chat_set.erase(own_chat.front());
        own_chat.pop_front();
      }
    }
    if (own_chat_changed) {
      own_chat_changed();
    }
  }
  bool is_own_chat(Protocol_ChannelID_t channel_id, std::uint32_t from, std::uint32_t id, std::int64_t time) const {
    if (from == (std::uint32_t)session_id.i) {
      return true;
    }
    std::string key = own_chat_key(channel_id, id, time);
    std::lock_guard<std::mutex> lock(own_chat_mutex);
    return own_chat_set.contains(key);
  }
  fan::event::task_t restore() {
    if (auto logged = co_await ecps_expected(login()); !logged) {
      co_return;
    }
    (void)co_await ecps_expected(request_channel_list());
  }
  // An older server drops a connection that sends it a message it doesn't know. This turns true when the server
  // sends the name message right after login, which only a newer one does, and every newer message waits for it
  std::atomic<bool> server_new {false};
  // someone who left and came back soon after (an update, a lost connection) gets a blue dot by their name for a
  // while. By name: coming back gives them a new session id
  std::unordered_map<std::string, std::uint64_t> left_at_ns;
  std::unordered_map<std::string, std::uint64_t> came_back_ns;
  static constexpr std::uint64_t came_back_window_ns = 180'000'000'000ull;
  // filled when the connection is lost, taken by the gui (resume_join) to join them again
  std::mutex rejoin_mutex;
  std::vector<std::string> rejoin_after_reconnect;
  std::string own_after_reconnect; // our own channel we were in
  // channels joined by themselves (auto join, going back after a reconnect): a password error there asks nothing
  std::unordered_set<std::uint32_t> quiet_joins;

  // who played a MIDI note lately, for the piano meter in the users list: per session the time and loudness of the
  // last note. The sender comes in the message's id (session + 1) from a newer server, the host's notes need none
  mutable std::mutex midi_activity_mutex;
  std::unordered_map<std::uint32_t, std::pair<std::uint64_t, float>> midi_activity;
  void note_midi(std::uint32_t session, std::uint8_t status, std::uint8_t data2) {
    if ((status & 0xF0) != 0x90 || data2 == 0) {
      return;
    }
    std::lock_guard<std::mutex> lock(midi_activity_mutex);
    midi_activity[session] = { fan::event::now(), data2 / 127.f };
  }
  // -1 when no note came from them in the last few seconds (no meter), else the meter, 0..1, falling after a note
  float midi_level(std::uint32_t session) const {
    std::lock_guard<std::mutex> lock(midi_activity_mutex);
    auto found = midi_activity.find(session);
    if (found == midi_activity.end()) {
      return -1.f;
    }
    float since = (float)(fan::event::now() - found->second.first) / 1e9f;
    if (since > 5.f) {
      return -1.f;
    }
    return std::max(0.f, found->second.second * (1.f - since / 0.8f));
  }
  std::uint32_t channel_host_session(Protocol_ChannelID_t channel_id) const {
    for (const auto& channel : available_channels) {
      if (channel.channel_id.i == channel_id.i && channel.host_session_id.i != decltype(channel.host_session_id.i)(-1)) {
        return (std::uint32_t)channel.host_session_id.i;
      }
    }
    return (std::uint32_t)-1;
  }
  std::string reshare_after_reconnect;
  // sharing until the connection was lost and not stopped since: the screen stays open for it. A browser opens it
  // only after a click, and Linux may ask which one, so a share let go of did not come back
  std::atomic<bool> share_comes_back {false};
  // After an update, while the old version still shares: the capture and the encoder run until then (fan::event::now
  // time) without sending, opening them took over two seconds
  std::atomic<std::uint64_t> share_warms_until {0};
  bool reshare_own = false;

  // the name this client wants (from the config) and what the server last answered
  std::string desired_username;
  // when to ask for the saved name again after it came back taken (0 none), and how many times it was asked
  std::uint64_t username_retry_at = 0;
  // the version before this one still goes by our name (update_swap.h), it is asked for once that one is gone
  std::atomic<bool> name_waits {false};
  int username_retries = 0;
  fan::event::task_t task_username_retry;
  mutable std::mutex username_mutex;
  std::string my_username;
  std::string username_result_name;
  std::atomic<std::uint8_t> username_result {0};
  std::atomic<std::uint32_t> username_result_seq {0};

  // Who shares in each channel, as the server last said (the network thread writes, the UI reads), and a flag that
  // tells the receive path the watched streamer changed: the next video packet starts a new sequence, whatever
  // its number is
  mutable std::mutex streamers_mutex;
  std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> channel_streamers;
  std::atomic<bool> view_resync {false};

  std::vector<std::uint32_t> streamers_of(Protocol_ChannelID_t channel_id) const {
    std::lock_guard<std::mutex> lock(streamers_mutex);
    auto it = channel_streamers.find((std::uint32_t)channel_id.i);
    return it == channel_streamers.end() ? std::vector<std::uint32_t>() : it->second;
  }

  fan::event::task_t send_stream_state(Protocol_ChannelID_t channel_id, Protocol_ChannelSessionID_t channel_session_id, bool streaming) {
    if (!server_new.load()) {
      co_return;
    }
    Protocol_C2S_t::Channel_ScreenShare_Share_StreamState_t rest;
    std::memset(&rest, 0, sizeof(rest));
    rest.ChannelID = channel_id;
    rest.ChannelSessionID = channel_session_id;
    rest.Streaming = streaming ? 1 : 0;
    (void)co_await ecps_expected(tcp_write(Protocol_C2S_t::Channel_ScreenShare_Share_StreamState, &rest, sizeof(rest)));
  }

  fan::event::task_t send_watch(Protocol_ChannelID_t channel_id, Protocol_ChannelSessionID_t channel_session_id, Protocol_SessionID_t source) {
    if (!server_new.load()) {
      co_return;
    }
    Protocol_C2S_t::Channel_ScreenShare_View_Watch_t rest;
    std::memset(&rest, 0, sizeof(rest));
    rest.ChannelID = channel_id;
    rest.ChannelSessionID = channel_session_id;
    rest.HasSource = 1;
    rest.Source = source;
    if (auto sent = co_await ecps_expected(tcp_write(Protocol_C2S_t::Channel_ScreenShare_View_Watch, &rest, sizeof(rest))); !sent) {
      co_return;
    }
    // what came before this was somebody else's
    if (view_not_chosen.exchange(false)) {
      view_resync = true;
      view_need_keyframe = true;
    }
    // a new picture starts with a keyframe, ask the new streamer for one
    (void)co_await ecps_expected(send_idr_request(channel_id));
  }

  fan::event::task_t send_set_username(std::string name) {
    if (!server_new.load()) {
      co_return;
    }
    Protocol_C2S_t::SetUsername_t rest;
    std::memset(&rest, 0, sizeof(rest));
    std::strncpy(rest.Name, name.c_str(), sizeof(rest.Name) - 1);
    (void)co_await ecps_expected(tcp_write(Protocol_C2S_t::SetUsername, &rest, sizeof(rest)));
  }

  fan::event::task_t login() {
    Protocol_C2S_t::Request_Login_t rest;
    rest.Type = Protocol::LoginType_t::Anonymous;
    if (auto sent = co_await ecps_expected(tcp_write(Protocol_C2S_t::Request_Login, &rest, sizeof(rest))); !sent) {
      // the reason points at the expected's string, which lives until login_fail_cb is done
      login_fail_cb(fan::exception_t{ sent.error().c_str() });
    }
  }
  bool verify_server_key(const fan::network::crypto::x25519_key_t& key) {
    using namespace fan::network::crypto;
    std::string host = ip + ":" + std::to_string(port);
    switch (check_pinned_key(known_hosts_path, host, key)) {
      case pin_result_e::matched: return true;
      case pin_result_e::pinned: fan::print("pinned server key for", host, to_hex(key.data(), key.size())); return true;
      case pin_result_e::mismatch: fan::print("server key for", host, "changed, refusing. delete its line in", known_hosts_path, "if this is expected"); return false;
      default: fan::print("failed to write", known_hosts_path); return false;
    }
  }
  fan::event::runv_t<Protocol_ChannelID_t> channel_create() {
    Protocol_C2S_t::CreateChannel_t rest;
    rest.Type = Protocol::ChannelType_ScreenShare_e;
    uint32_t request_id = co_await tcp_write(Protocol_C2S_t::CreateChannel, &rest, sizeof(rest));
    pending_requests[request_id] = pending_request_t{
      .request_id = request_id,
      .continuation = {},
      .channel_id = 0,
      .completed = false
    };
    Protocol_ChannelID_t channel_id = co_await channel_create_awaiter(*this, request_id);
    if (!is_channel_id_valid(channel_id)) {
      throw std::runtime_error("the server refused to create the channel");
    }
    if (!own_channel_title.empty()) {
      pending_renames.set((std::uint32_t)channel_id.i, own_channel_title,
        Protocol_MessageTraits::retries<ProtocolUDP::C2S_t::Channel_Rename_t>());
    }
    co_return channel_id;
  }
  // answers the coroutine waiting in channel_create
  void finish_request(uint32_t request_id, Protocol_ChannelID_t channel_id) {
    auto it = pending_requests.find(request_id);
    if (it == pending_requests.end()) {
      return;
    }
    it->second.channel_id = channel_id;
    it->second.completed = true;
    if (it->second.continuation) {
      it->second.continuation.resume();
    }
  }
  // the channel is listed as joined at once, a JoinChannel_Error from the server takes it out again
  // A password given here is tried, otherwise the one saved for this channel. A channel without one is joined as before
  fan::event::task_t channel_join(Protocol_ChannelID_t channel_id, bool is_own_channel = false, std::string password = {}) {
    channel_info_t ci;
    password = trim_password(password);
    bool password_given = !password.empty();
    if (password.empty() && !is_own_channel) {
      password = saved_password(channel_id);
    }
    // already in it, or a join on its way: a second one would put us in the channel twice, and the two entries would
    // tell the server sharing and not sharing in turn. Only a password typed in goes next to a join without one
    std::uint32_t key = (std::uint32_t)channel_id.i;
    bool on_the_way = std::find(joins_on_the_way.begin(), joins_on_the_way.end(), key) != joins_on_the_way.end();
    if (auto* existing = find_channel(channel_id); (existing && (existing->join_confirmed || !password_given)) ||
      (on_the_way && !password_given)) {
      co_return;
    }
    joins_on_the_way.push_back(key);
    // our own channel takes one only when given (the kept one we join back after a restart): a new one has none
    if (!password.empty()) {
      Protocol_C2S_t::JoinChannelPassword_t rest;
      std::memset(&rest, 0, sizeof(rest));
      rest.ChannelID = channel_id;
      std::memcpy(rest.Password, password.data(), std::min(password.size(), sizeof(rest.Password) - 1));
      ci.join_request_id = co_await tcp_write(Protocol_C2S_t::JoinChannelPassword, &rest, sizeof(rest));
      ci.password = password;
    }
    else {
      ci.join_request_id = co_await tcp_write(Protocol_C2S_t::JoinChannel, &channel_id, sizeof(channel_id));
    }
    ci.is_own = is_own_channel;
    channel_added(channel_id, std::move(ci));
    if (auto it = std::find(joins_on_the_way.begin(), joins_on_the_way.end(), key); it != joins_on_the_way.end()) {
      joins_on_the_way.erase(it);
    }
    // (not chosen yet: asked for with the choice, a sharer makes only one a second)
    if (!view_not_chosen.load()) {
      co_await send_idr_request(channel_id);
    }
    did_just_join = !is_own_channel;
  }

  // ---- channel passwords --------------------------------------------------------------------------------------
  // A password is kept per server and channel name (channels are named after their host), so it is asked for once
  struct password_prompt_t {
    bool wanted = false;
    bool wrong = false;
    bool too_many = false; // after wrong ones, the server looks at no more for a while
    Protocol_ChannelID_t channel_id = 0;
    std::string name;
  };
  // the name we give our channel, empty keeps our username. Given again to a channel we make after a reconnect
  std::string own_channel_title;
  // names given to our channels, sent again by probe_voice until the list shows them
  fan::retry_until_known_t<std::uint32_t, std::string> pending_renames;
  // voice and chat are optional too: a server that ignores the probe is left alone after a few tries
  fan::retry_until_known_t<std::uint32_t, std::uint8_t> voice_probes;
  fan::retry_until_known_t<std::uint32_t, std::uint8_t> chat_probes;
  fan::retry_until_known_t<std::uint32_t, std::uint8_t> draw_probes;
  void channel_rename(Protocol_ChannelID_t channel_id, std::string name) {
    name = channel_title_of(name);
    own_channel_title = name;
    pending_renames.set((std::uint32_t)channel_id.i, name,
      Protocol_MessageTraits::retries<ProtocolUDP::C2S_t::Channel_Rename_t>());
    voice_probed_at = {};
  }
  std::mutex password_mutex;
  std::unordered_map<std::string, std::string> channel_passwords;
  password_prompt_t password_prompt;
  std::function<void()> passwords_changed;

  std::string password_key(const std::string& channel_name) const {
    return ip + ":" + std::to_string(port) + "/" + channel_name;
  }
  std::string channel_name_of(Protocol_ChannelID_t channel_id) const {
    for (const auto& channel : available_channels) {
      if (channel.channel_id.i == channel_id.i) {
        return channel.name;
      }
    }
    return {};
  }
  // spaces and line ends copied along with a password from chat are not part of it, on either side
  static std::string trim_password(std::string password) {
    auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\0'; };
    while (!password.empty() && space(password.back())) {
      password.pop_back();
    }
    std::size_t start = 0;
    while (start < password.size() && space(password[start])) {
      ++start;
    }
    return password.substr(start);
  }
  // a channel's name as the server keeps it: at most 31 bytes, cut between two characters and not in one
  static std::string channel_title_of(const std::string& name) {
    std::string title = trim_password(name);
    std::size_t end = std::min<std::size_t>(title.size(), 31);
    while (end > 0 && end < title.size() && ((std::uint8_t)title[end] & 0xC0) == 0x80) {
      --end;
    }
    return title.substr(0, end);
  }
  std::string saved_password(Protocol_ChannelID_t channel_id) {
    std::string name = channel_name_of(channel_id);
    if (name.empty()) {
      return {};
    }
    std::lock_guard<std::mutex> lock(password_mutex);
    auto it = channel_passwords.find(password_key(name));
    return it == channel_passwords.end() ? std::string() : it->second;
  }
  void remember_password(const std::string& channel_name, const std::string& password) {
    if (channel_name.empty() || password.empty()) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(password_mutex);
      auto& saved = channel_passwords[password_key(channel_name)];
      if (saved == password) {
        return;
      }
      saved = password;
    }
    if (passwords_changed) {
      passwords_changed();
    }
  }
  void forget_password(const std::string& channel_name) {
    {
      std::lock_guard<std::mutex> lock(password_mutex);
      if (channel_passwords.erase(password_key(channel_name)) == 0) {
        return;
      }
    }
    if (passwords_changed) {
      passwords_changed();
    }
  }
  // only a v0.99 server knows the command, the voice probe is how that shows
  bool channel_passwords_supported(Protocol_ChannelID_t channel_id) const {
    return voice_known(channel_id);
  }
  // an empty password removes it
  fan::event::task_t channel_set_password(Protocol_ChannelID_t channel_id, std::string password) {
    if (!channel_passwords_supported(channel_id)) {
      co_return;
    }
    password = trim_password(password);
    Protocol_C2S_t::SetChannelPassword_t rest;
    std::memset(&rest, 0, sizeof(rest));
    rest.ChannelID = channel_id;
    std::memcpy(rest.Password, password.data(), std::min(password.size(), sizeof(rest.Password) - 1));
    co_await tcp_write(Protocol_C2S_t::SetChannelPassword, &rest, sizeof(rest));
    // kept under this channel's own name, so another channel of ours doesn't take its password over
    std::string name = channel_name_of(channel_id);
    if (name.empty()) {
      name = own_channel_title.empty() ? get_current_username() : own_channel_title;
    }
    if (password.empty()) {
      forget_password(name);
    }
    else {
      remember_password(name, password);
    }
    co_await request_channel_list();
  }

  // leaves a channel: the server is told, and everything kept about the channel here goes
  fan::event::task_t channel_quit(Protocol_ChannelID_t channel_id) {
    auto* channel = find_channel(channel_id);
    if (!channel) {
      co_return;
    }
    Protocol_C2S_t::QuitChannel_t rest;
    rest.ChannelID = channel_id;
    rest.ChannelSessionID = channel->session_id;
    forget_channel(channel_id);
    co_await tcp_write(Protocol_C2S_t::QuitChannel, &rest, sizeof(rest));
  }

  void forget_channel(Protocol_ChannelID_t channel_id) {
    channel_info.erase(std::remove_if(channel_info.begin(), channel_info.end(),
      [&](const auto& channel) { return channel.channel_id.i == channel_id.i; }), channel_info.end());
    channel_sessions.erase(channel_id.i);
    {
      std::lock_guard<std::mutex> lock(chat_mutex);
      chat_messages.erase((std::uint32_t)channel_id.i);
      chat_channels.erase((std::uint32_t)channel_id.i);
      chat_live.erase((std::uint32_t)channel_id.i);
    }
    {
      std::lock_guard<std::mutex> lock(draw_mutex);
      draw_channels.erase((std::uint32_t)channel_id.i);
    }
    {
      std::lock_guard<std::mutex> lock(voice_mutex);
      voice_members.erase((std::uint32_t)channel_id.i);
      voice_muted.erase((std::uint32_t)channel_id.i);
    }
    std::lock_guard<std::mutex> lock(streamers_mutex);
    channel_streamers.erase((std::uint32_t)channel_id.i);
  }

  mutable std::mutex voice_mutex;
  std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> voice_members;
  // who in the voice chat muted their own microphone, as the server tells it. An older server never does
  std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> voice_muted;
  bool voice_muted_by_self(Protocol_ChannelID_t channel_id, std::uint32_t session) const {
    std::lock_guard<std::mutex> lock(voice_mutex);
    auto it = voice_muted.find((std::uint32_t)channel_id.i);
    return it != voice_muted.end() && std::find(it->second.begin(), it->second.end(), session) != it->second.end();
  }
  std::chrono::steady_clock::time_point voice_probed_at{};
  std::function<void(Protocol_ChannelID_t channel_id, std::uint32_t session, const uint8_t* data, uintptr_t size)> voice_cb;
  // a listener's report on our voice: its loss in percent and the packets it asks for again
  std::function<void(Protocol_ChannelID_t channel_id, std::uint32_t listener, std::uint8_t loss, const uint16_t* missing,
    std::uint8_t count)> voice_feedback_cb;

  bool voice_known(Protocol_ChannelID_t channel_id) const {
    std::lock_guard<std::mutex> lock(voice_mutex);
    return voice_members.contains((std::uint32_t)channel_id.i);
  }
  std::vector<std::uint32_t> voice_members_of(Protocol_ChannelID_t channel_id) const {
    std::lock_guard<std::mutex> lock(voice_mutex);
    auto it = voice_members.find((std::uint32_t)channel_id.i);
    return it == voice_members.end() ? std::vector<std::uint32_t>() : it->second;
  }
  fan::event::task_t write_voice(Protocol_ChannelID_t channel_id, const void* data, uintptr_t size) {
    if (size) {
      last_voice_send_ns.store(fan::event::now(), std::memory_order_relaxed);
    }
    if (auto* channel = find_channel(channel_id)) {
      ProtocolUDP::C2S_t::Channel_Voice_Data_t rest;
      rest.ChannelID = channel->channel_id;
      rest.ChannelSessionID = channel->session_id;
      co_await udp_write(0, ProtocolUDP::C2S_t::Channel_Voice_Data, rest, data, size);
    }
  }
  fan::event::task_t write_voice_feedback(Protocol_ChannelID_t channel_id, std::uint32_t speaker, std::uint8_t loss,
    const std::vector<std::uint16_t>& missing) {
    if (auto* channel = find_channel(channel_id)) {
      ProtocolUDP::C2S_t::Channel_Voice_Feedback_t rest{};
      rest.ChannelID = channel->channel_id;
      rest.ChannelSessionID = channel->session_id;
      rest.Target = Protocol_SessionID_t((Protocol_SessionID_t::Type)speaker);
      rest.Loss = loss;
      rest.Count = (uint8_t)std::min<std::size_t>(missing.size(), 16);
      for (std::size_t i = 0; i < rest.Count; ++i) {
        rest.Missing[i] = missing[i];
      }
      co_await udp_write(0, ProtocolUDP::C2S_t::Channel_Voice_Feedback, rest, &rest, 0);
    }
  }
  // Joined is bits: 1 in the voice chat, 2 microphone muted, 4 tell me who is muted. Leaving is a plain 0, and an
  // older server takes any other number as joined
  fan::event::task_t send_voice_join(Protocol_ChannelID_t channel_id, bool joined, bool muted = false) {
    voice_joined.store(joined);
    if (auto* channel = find_channel(channel_id)) {
      Protocol_C2S_t::Channel_Voice_Join_t rest;
      rest.ChannelID = channel->channel_id;
      rest.ChannelSessionID = channel->session_id;
      rest.Joined = joined ? (std::uint8_t)(1 | 4 | (muted ? 2 : 0)) : (std::uint8_t)0;
      co_await tcp_write(Protocol_C2S_t::Channel_Voice_Join, &rest, sizeof(rest));
    }
  }
  fan::event::task_t probe_voice() {
    auto now = std::chrono::steady_clock::now();
    if (now - voice_probed_at < std::chrono::seconds(2)) {
      co_return;
    }
    voice_probed_at = now;
    auto channel_id_of = [](std::uint32_t id) { return Protocol_ChannelID_t((std::uint16_t)id); };
    auto channel_confirmed = [&](Protocol_ChannelID_t id) {
      return std::any_of(channel_info.begin(), channel_info.end(), [&](const channel_info_t& ch) {
        return ch.channel_id.i == id.i && ch.join_confirmed;
      });
    };
    // names given to our channels, sent again every 2 s until the channel list shows them (udp can get lost)
    for (auto id : pending_renames.due(
      [&](std::uint32_t id, const std::string& wanted) {
        Protocol_ChannelID_t channel_id = channel_id_of(id);
        std::string listed = channel_name_of(channel_id);
        std::string expected = wanted.empty() ? get_current_username() : wanted;
        return channel_confirmed(channel_id) && !listed.empty() && listed == expected;
      },
      [&](std::uint32_t id, const std::string&) { return channel_confirmed(channel_id_of(id)); })) {
      const std::string& wanted = pending_renames.entries[id].request;
      ProtocolUDP::C2S_t::Channel_Rename_t rest;
      std::memset(&rest, 0, sizeof(rest));
      rest.ChannelID = channel_id_of(id);
      if (auto* channel = find_channel(rest.ChannelID)) {
        rest.ChannelSessionID = channel->session_id;
      }
      std::memcpy(rest.Name, wanted.data(), std::min(wanted.size(), sizeof(rest.Name) - 1));
      co_await udp_write(0, ProtocolUDP::C2S_t::Channel_Rename, rest, nullptr, 0);
    }
    // voice and chat are optional too: a server that ignores them is left alone after a few tries
    for (auto id : voice_probes.due(
      [&](std::uint32_t id, auto&) { return voice_known(channel_id_of(id)); },
      [&](std::uint32_t id, auto&) { return channel_confirmed(channel_id_of(id)); })) {
      co_await write_voice(channel_id_of(id), nullptr, 0);
    }
    for (auto id : chat_probes.due(
      [&](std::uint32_t id, auto&) { return chat_known(channel_id_of(id)); },
      [&](std::uint32_t id, auto&) { return channel_confirmed(channel_id_of(id)); })) {
      auto* channel = find_channel(channel_id_of(id));
      if (!channel) {
        continue;
      }
      ProtocolUDP::C2S_t::Channel_Chat_Probe_t rest;
      rest.ChannelID = channel->channel_id;
      rest.ChannelSessionID = channel->session_id;
      co_await udp_write(0, ProtocolUDP::C2S_t::Channel_Chat_Probe, rest, nullptr, 0);
    }
    for (auto id : draw_probes.due(
      [&](std::uint32_t id, auto&) { return draw_known(channel_id_of(id)); },
      [&](std::uint32_t id, auto&) { return channel_confirmed(channel_id_of(id)); })) {
      auto* channel = find_channel(channel_id_of(id));
      if (!channel) {
        continue;
      }
      ProtocolUDP::C2S_t::Channel_Draw_t rest;
      std::memset(&rest, 0, sizeof(rest));
      rest.ChannelID = channel->channel_id;
      rest.ChannelSessionID = channel->session_id;
      rest.Flags = Protocol::DrawFlag_Hello;
      co_await udp_write(0, ProtocolUDP::C2S_t::Channel_Draw, rest, nullptr, 0);
    }
  }

  // ---- chat -----------------------------------------------------------------------------------------------------
  // per channel, the messages the server sent (its history first). Written by the network thread, read by the gui
  struct chat_message_t {
    std::uint32_t id = 0;
    std::uint32_t from = 0;
    std::string name;
    std::int64_t time = 0;
    std::string text;
    // changed after it was sent, known only to those who were there when it happened
    bool edited = false;
  };
  mutable std::mutex chat_mutex;
  std::unordered_map<std::uint32_t, std::vector<chat_message_t>> chat_messages;
  std::unordered_map<std::uint32_t, bool> chat_channels;
  // channels whose history has arrived: a message in them after that is new, and someone else's makes a sound
  std::unordered_set<std::uint32_t> chat_live;
  // goes up with every message, the gui scrolls down when it changed
  std::atomic<std::uint64_t> chat_revision{0};

  bool chat_known(Protocol_ChannelID_t channel_id) const {
    std::lock_guard<std::mutex> lock(chat_mutex);
    return chat_channels.contains((std::uint32_t)channel_id.i);
  }
  std::vector<chat_message_t> chat_of(Protocol_ChannelID_t channel_id) const {
    std::lock_guard<std::mutex> lock(chat_mutex);
    auto it = chat_messages.find((std::uint32_t)channel_id.i);
    return it == chat_messages.end() ? std::vector<chat_message_t>() : it->second;
  }
  void on_chat_message(Protocol_ChannelID_t channel_id, chat_message_t message) {
    {
      std::lock_guard<std::mutex> lock(chat_mutex);
      chat_channels[(std::uint32_t)channel_id.i] = true;
      auto& list = chat_messages[(std::uint32_t)channel_id.i];
      // a message with an id that is here already is the history repeating after a reconnect, or the server telling
      // that it was edited (new text) or deleted (no text)
      for (auto have = list.begin(); have != list.end(); ++have) {
        if (have->id != message.id) {
          continue;
        }
        if (message.text.empty()) {
          list.erase(have);
        }
        else if (message.text != have->text) {
          have->text = std::move(message.text);
          have->edited = true;
        }
        else {
          return;
        }
        chat_revision.fetch_add(1);
        return;
      }
      if (message.text.empty()) {
        return; // a delete of one this client never had
      }
      if (chat_live.contains((std::uint32_t)channel_id.i) && message.from != (std::uint32_t)session_id.i) {
        notify_sounds.request(notify_sounds_t::message);
      }
      // one we just wrote (live, not the history: an old message can carry our session number from someone else)
      if (chat_live.contains((std::uint32_t)channel_id.i) && message.from == (std::uint32_t)session_id.i) {
        remember_own_chat(channel_id, message.id, message.time);
      }
      list.push_back(std::move(message));
      std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
      if (list.size() > 500) {
        list.erase(list.begin(), list.begin() + (list.size() - 500));
      }
    }
    chat_revision.fetch_add(1);
  }
  void on_chat_known(Protocol_ChannelID_t channel_id) {
    {
      std::lock_guard<std::mutex> lock(chat_mutex);
      chat_channels[(std::uint32_t)channel_id.i] = true;
      chat_live.insert((std::uint32_t)channel_id.i);
    }
    // the history that came with joining isn't new: it doesn't count as unread
    chat_history_revision.store(chat_revision.load());
  }
  std::atomic<std::uint64_t> chat_history_revision{0};

  // ---- drawing on a shared screen ---------------------------------------------------------------------------------
  // Lines viewers draw on the screen they watch, seen by everyone watching it and by the one sharing it. They fade
  // a few seconds after the last piece came. Written by the network thread and the gui, read by the gui
  struct draw_stroke_t {
    std::uint32_t from = 0;
    std::uint32_t source = 0;
    std::uint32_t id = 0;
    std::uint32_t color = 0; // RGBA, red in the lowest byte
    f32_t width = 4;         // pixels on a screen 1080 high
    // one piece each, 0..1 across the screen; each starts where the one before ended
    std::vector<std::vector<fan::vec2>> parts;
    std::int64_t last_ms = 0;
  };
  static constexpr std::int64_t draw_keep_ms = 6000;
  static constexpr std::int64_t draw_fade_ms = 1500;
  mutable std::mutex draw_mutex;
  // channels whose server answered the Hello
  std::unordered_set<std::uint32_t> draw_channels;
  std::vector<draw_stroke_t> draw_strokes;
  // goes up with every change, the overlay window redraws when it moved
  std::atomic<std::uint64_t> draw_revision{0};

  static std::int64_t draw_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }
  bool draw_known(Protocol_ChannelID_t channel_id) const {
    std::lock_guard<std::mutex> lock(draw_mutex);
    return draw_channels.contains((std::uint32_t)channel_id.i);
  }
  void on_draw_known(Protocol_ChannelID_t channel_id) {
    std::lock_guard<std::mutex> lock(draw_mutex);
    draw_channels.insert((std::uint32_t)channel_id.i);
  }
  // a piece of a line, or a Clear that wipes everything on Source's screen
  void on_draw_piece(std::uint32_t from, std::uint32_t source, std::uint32_t id, std::uint32_t color, f32_t width,
    std::uint8_t flags, std::vector<fan::vec2> points) {
    std::lock_guard<std::mutex> lock(draw_mutex);
    draw_revision.fetch_add(1);
    if (flags & Protocol::DrawFlag_Clear) {
      std::erase_if(draw_strokes, [&](const auto& stroke) { return stroke.source == source; });
      return;
    }
    if (points.empty()) {
      return;
    }
    std::int64_t now = draw_now_ms();
    for (auto& stroke : draw_strokes) {
      if (stroke.from == from && stroke.source == source && stroke.id == id) {
        stroke.parts.push_back(std::move(points));
        stroke.last_ms = now;
        return;
      }
    }
    draw_stroke_t stroke;
    stroke.from = from;
    stroke.source = source;
    stroke.id = id;
    stroke.color = color;
    stroke.width = std::clamp(width, 1.f, 40.f);
    stroke.parts.push_back(std::move(points));
    stroke.last_ms = now;
    draw_strokes.push_back(std::move(stroke));
    if (draw_strokes.size() > 300) {
      draw_strokes.erase(draw_strokes.begin());
    }
  }
  // the lines on Source's screen, the faded ones dropped
  std::vector<draw_stroke_t> draw_strokes_of(std::uint32_t source) {
    std::lock_guard<std::mutex> lock(draw_mutex);
    std::int64_t now = draw_now_ms();
    std::erase_if(draw_strokes, [&](const auto& stroke) { return now - stroke.last_ms > draw_keep_ms + draw_fade_ms; });
    std::vector<draw_stroke_t> out;
    for (const auto& stroke : draw_strokes) {
      if (stroke.source == source) {
        out.push_back(stroke);
      }
    }
    return out;
  }
  // how strongly a line still shows, 1 until it starts to fade
  static f32_t draw_alpha(const draw_stroke_t& stroke, std::int64_t now) {
    std::int64_t age = now - stroke.last_ms - draw_keep_ms;
    return age <= 0 ? 1.f : std::max(0.f, 1.f - (f32_t)age / draw_fade_ms);
  }
  // over udp: a lost piece leaves a gap in the line. A Clear goes three times
  fan::event::task_t send_draw(Protocol_ChannelID_t channel_id, std::uint32_t source, std::uint32_t id,
    std::uint32_t color, std::uint8_t width, std::uint8_t flags, std::vector<fan::vec2> points) {
    auto* channel = find_channel(channel_id);
    if (!channel || !draw_known(channel_id)) {
      co_return;
    }
    ProtocolUDP::C2S_t::Channel_Draw_t rest;
    std::memset(&rest, 0, sizeof(rest));
    rest.ChannelID = channel->channel_id;
    rest.ChannelSessionID = channel->session_id;
    rest.Source = Protocol_SessionID_t((Protocol_SessionID_t::Type)source);
    rest.StrokeID = id;
    rest.Color = color;
    rest.Width = width;
    rest.Flags = flags;
    std::size_t count = std::min(points.size(), Protocol::DrawPointsMax);
    rest.Count = (std::uint8_t)count;
    for (std::size_t i = 0; i < count; ++i) {
      rest.Points[i * 2] = (std::uint16_t)std::lround(std::clamp(points[i].x, 0.f, 1.f) * 65535.f);
      rest.Points[i * 2 + 1] = (std::uint16_t)std::lround(std::clamp(points[i].y, 0.f, 1.f) * 65535.f);
    }
    for (int i = 0, copies = (flags & Protocol::DrawFlag_Clear) ? 3 : 1; i < copies; ++i) {
      co_await udp_write(0, ProtocolUDP::C2S_t::Channel_Draw, rest, nullptr, 0);
    }
  }
  // only into a channel whose server answered the probe, an older one would close the connection
  fan::event::task_t send_chat(Protocol_ChannelID_t channel_id, std::string text) {
    auto* channel = find_channel(channel_id);
    if (!channel || !chat_known(channel_id) || text.find_first_not_of(" \t\r\n\v\f") == std::string::npos) {
      co_return;
    }
    Protocol_C2S_t::Channel_Chat_Send_t rest;
    std::memset(&rest, 0, sizeof(rest));
    rest.ChannelID = channel->channel_id;
    rest.ChannelSessionID = channel->session_id;
    std::size_t length = std::min(text.size(), sizeof(rest.Text));
    rest.Length = (std::uint16_t)length;
    std::memcpy(rest.Text, text.data(), length);
    co_await tcp_write(Protocol_C2S_t::Channel_Chat_Send, &rest, sizeof(rest));
  }
  // edits a message (new text) or deletes it (empty text): the author may do both, the channel's host may delete.
  // Over udp, so a server without it ignores it, and sent three times in case one is lost: the server does the
  // same thing for a copy
  fan::event::task_t change_chat(Protocol_ChannelID_t channel_id, std::uint32_t message_id, std::string text) {
    auto* channel = find_channel(channel_id);
    if (!channel || !chat_known(channel_id)) {
      co_return;
    }
    ProtocolUDP::C2S_t::Channel_Chat_Change_t rest;
    std::memset(&rest, 0, sizeof(rest));
    rest.ChannelID = channel->channel_id;
    rest.ChannelSessionID = channel->session_id;
    rest.MessageId = message_id;
    std::size_t length = std::min(text.size(), sizeof(rest.Text));
    rest.Length = (std::uint16_t)length;
    std::memcpy(rest.Text, text.data(), length);
    for (int i = 0; i < 3; ++i) {
      co_await udp_write(0, ProtocolUDP::C2S_t::Channel_Chat_Change, rest, nullptr, 0);
    }
  }
  // the host deletes its own channel. The server sends everyone in it out, this client included
  fan::event::task_t delete_channel(Protocol_ChannelID_t channel_id) {
    auto* channel = find_channel(channel_id);
    if (!channel) {
      co_return;
    }
    ProtocolUDP::C2S_t::Channel_Delete_t rest;
    rest.ChannelID = channel->channel_id;
    rest.ChannelSessionID = channel->session_id;
    for (int i = 0; i < 3; ++i) {
      co_await udp_write(0, ProtocolUDP::C2S_t::Channel_Delete, rest, nullptr, 0);
    }
    co_await request_channel_list();
  }

  // the host puts someone out of its channel. An older server ignores it
  fan::event::task_t remove_session(Protocol_ChannelID_t channel_id, std::uint32_t session) {
    auto* channel = find_channel(channel_id);
    if (!channel) {
      co_return;
    }
    ProtocolUDP::C2S_t::Channel_Remove_t rest;
    rest.ChannelID = channel->channel_id;
    rest.ChannelSessionID = channel->session_id;
    rest.Target.i = session;
    for (int i = 0; i < 3; ++i) {
      co_await udp_write(0, ProtocolUDP::C2S_t::Channel_Remove, rest, nullptr, 0);
    }
  }
  // why there is no channel, told where the stream would be until one is joined
  enum class channel_notice_e : std::uint8_t { none, removed, limit };
  std::atomic<channel_notice_e> channel_notice {channel_notice_e::none};

  bool is_channel_id_valid(Protocol_ChannelID_t channel_id) const {
    return channel_id.i != (uint16_t)-1 && channel_id.i != 0;
  }
  bool is_channel_available(Protocol_ChannelID_t channel_id) const {
    return is_channel_id_valid(channel_id) && std::any_of(available_channels.begin(), available_channels.end(),
      [channel_id](const channel_list_info_t& channel) {
        return channel.channel_id.i == channel_id.i;
      });
  }
  bool is_channel_joined(Protocol_ChannelID_t channel_id) const {
    return is_channel_id_valid(channel_id) && find_channel(channel_id);
  }

  bool is_current_user_host_of_channel(Protocol_ChannelID_t channel) const {
    auto session_it = channel_sessions.find(channel);
    if (session_it == channel_sessions.end()) {
      return false;
    }

    // by session, not by name: two clients can both be called User_1
    for (const auto& session : session_it->second) {
      if (session.is_host && session.session_id.i == session_id.i) {
        return true;
      }
    }
    return false;
  }

  // channels this client hosts: it created them, or the session list names it the host
  bool is_hosting_channel(Protocol_ChannelID_t channel_id) const {
    for (const auto& channel : channel_info) {
      if (channel.channel_id.i == channel_id.i) {
        return channel.is_own || is_current_user_host_of_channel(channel_id);
      }
    }
    return false;
  }

  bool is_hosting_any_channel() const {
    return std::any_of(channel_info.begin(), channel_info.end(), [this](const channel_info_t& channel) {
      return is_hosting_channel(channel.channel_id);
    });
  }

  fan::event::task_t task_tcp_read;

  std::string ip;
  uint16_t port;
  fan::network::tcp_t tcp_client;
  fan::network::udp_t udp_client;
  fan::event::task_t task_udp_listen;
  uint64_t keepalive_sent_time = 0;
  f32_t ping_ms = 0;

  std::function<void(fan::exception_t)> login_fail_cb;
  std::function<void(const uint8_t*, uintptr_t)> audio_cb;
  fan::event::task_t task_supervisor;
  fan::event::task_t task_restore;
  fan::event::task_t task_keep_alive;
  // the page a phone on the same network uploads pictures to
  fan::network::http::server_t web_upload_server;
  fan::event::task_t web_upload_task;
  std::atomic<bool> web_upload_enabled{false};
  std::string web_upload_token;
  std::mutex web_upload_mutex;
  std::vector<std::pair<std::uint16_t, std::string>> web_upload_files;
  std::atomic<std::uint16_t> web_upload_channel{(std::uint16_t)-1};
  void start_web_upload(std::uint16_t port, const std::string& token);
  void stop_web_upload();
  std::vector<std::pair<std::uint16_t, std::string>> take_web_uploads();
  static constexpr std::uint64_t tcp_timeout_ns = 6'000'000'000;
  std::uint64_t last_rx = 0;
  // file transfers slow down while the stream or the voice chat is using the same uplink
  std::atomic<std::uint64_t> last_voice_send_ns{0};
  std::atomic<bool> voice_joined{false};
  // one more on every lost connection. The session id can't tell connections apart: a restarted server gives the
  // same ones out again
  std::atomic<std::uint32_t> connection_serial{0};
  std::uint64_t file_pace_next_ns = 0;
  bool connected = false;
  bool tcp_secure_ready = false;

  fan::event::task_t request_channel_list() {
    uint8_t a;
    co_await tcp_write(Protocol_C2S_t::RequestChannelList, &a, 1);
  }

  fan::event::task_t request_channel_session_list(Protocol_ChannelID_t channel_id) {
    Protocol_C2S_t::RequestChannelSessionList_t request;
    request.ChannelID = channel_id;
    co_await tcp_write(Protocol_C2S_t::RequestChannelSessionList, &request, sizeof(request));
  }



  std::string get_current_username() const {
    {
      // what the server told us is newer than what the user lists say
      std::lock_guard<std::mutex> lock(username_mutex);
      if (!my_username.empty()) {
        return my_username;
      }
    }
    for (const auto& [channel_id, sessions] : channel_sessions) {
      for (const auto& session : sessions) {
        if (session.session_id.i == this->session_id.i) {
          return session.username;
        }
      }
    }

    if (session_id.i != 0) {
      return "Anonymous_" + std::to_string(session_id.i);
    }

    return "Not Connected";
  }

  void set_channel_streaming(Protocol_ChannelID_t channel_id, bool streaming) {
    if (auto* channel = find_channel(channel_id)) {
      channel->is_streaming = streaming;
      channel->stream_start_timer.start();
    }
  }
  void set_channel_viewing(Protocol_ChannelID_t channel_id, bool viewing) {
    if (auto* channel = find_channel(channel_id)) {
      channel->is_viewing = viewing;
    }
  }
  bool is_channel_streaming(Protocol_ChannelID_t channel_id) const {
    auto* channel = find_channel(channel_id);
    return channel && channel->is_streaming;
  }
  uint64_t get_channel_stream_time(Protocol_ChannelID_t channel_id) {
    auto* channel = find_channel(channel_id);
    return channel ? channel->stream_start_timer.elapsed() : 0;
  }
  bool is_channel_viewing(Protocol_ChannelID_t channel_id) const {
    auto* channel = find_channel(channel_id);
    return channel && channel->is_viewing;
  }
  bool is_streaming_to_any_channel() const {
    return streaming_channel() != nullptr;
  }
  bool is_viewing_any_channel() const {
    return std::any_of(channel_info.begin(), channel_info.end(),
      [](const channel_info_t& ch) { return ch.is_viewing; });
  }
  // this viewer loses packets: told to the sharer of every watched channel, which sends less for a while
  fan::event::task_t report_loss(uint8_t percent) {
    std::vector<Protocol_ChannelID_t> viewed;
    for (const auto& channel : channel_info) {
      if (channel.is_viewing) {
        viewed.push_back(channel.channel_id);
      }
    }
    for (auto channel_id : viewed) {
      Protocol_C2S_t::Channel_ScreenShare_ViewToShare_t rest;
      std::memset(&rest, 0, sizeof(rest));
      rest.ChannelID = channel_id;
      rest.Flag = ProtocolChannel::ScreenShare::ChannelFlag::LossReport | (uint16_t(percent) << 8);
      if (auto sent = co_await ecps_expected(tcp_write(Protocol_C2S_t::Channel_ScreenShare_ViewToShare, &rest, sizeof(rest))); !sent) {
        co_return;
      }
    }
  }
  fan::event::task_t send_idr_request(Protocol_ChannelID_t channel_id) {
    Protocol_C2S_t::Channel_ScreenShare_ViewToShare_t rest;
    std::memset(&rest, 0, sizeof(rest));
    rest.ChannelID = channel_id;
    rest.Flag = ProtocolChannel::ScreenShare::ChannelFlag::ResetIDR;
    co_await tcp_write(Protocol_C2S_t::Channel_ScreenShare_ViewToShare, &rest, sizeof(rest));
  }
  // asks the streamer of every watched channel for a keyframe
  fan::event::task_t request_idr_reset() {
    ecps_flick("asking every watched sharer for a keyframe");
    // the list can change while a write is suspended
    std::vector<Protocol_ChannelID_t> viewed;
    for (const auto& channel : channel_info) {
      if (channel.is_viewing) {
        viewed.push_back(channel.channel_id);
      }
    }
    for (auto channel_id : viewed) {
      if (auto sent = co_await ecps_expected(send_idr_request(channel_id)); !sent) {
        co_return;
      }
    }
  }

  void update_host_mouse_coordinate(Protocol_ChannelID_t channel_id, const fan::vec2ui& pos);

  bool channel_list_received = false;

  struct pending_request_t {
    uint32_t request_id;
    std::coroutine_handle<> continuation;
    Protocol_ChannelID_t channel_id = 0;
    bool completed = false;
  };
  std::unordered_map<uint32_t, pending_request_t> pending_requests;

  fan::network::crypto::x25519_key_t handshake_private{};
  fan::network::crypto::x25519_key_t handshake_public{};
  fan::network::crypto::secure_channel_t udp_crypto;
  inline static const std::string known_hosts_path = "known_hosts";

  Protocol_SessionID_t session_id;

  struct channel_info_t {
    Protocol_ChannelID_t channel_id = 0;
    Protocol_ChannelSessionID_t session_id = 0;

    bool is_streaming = false;
    fan::time::timer stream_start_timer;
    bool is_viewing = false;
    bool is_own = false;
    uint32_t join_request_id = (uint32_t)-1;
    bool join_confirmed = false;
    std::string password; // sent with the join, kept when the server lets us in
    fan::time::timer joined_at;
    int flag = 0;
  };
  std::vector<channel_info_t> channel_info;
  // joins written to the server but not yet in channel_info: a second join of the same channel meanwhile is not sent
  std::vector<std::uint32_t> joins_on_the_way;

  // joined, or on the way: what every join sets up
  void channel_added(Protocol_ChannelID_t channel_id, channel_info_t ci) {
    ci.channel_id = channel_id;
    ci.joined_at.start();
    channel_info.emplace_back(std::move(ci));
    voice_probes.set((std::uint32_t)channel_id.i, 0, 5);
    chat_probes.set((std::uint32_t)channel_id.i, 0,
      Protocol_MessageTraits::retries<ProtocolUDP::C2S_t::Channel_Chat_Probe_t>());
    draw_probes.set((std::uint32_t)channel_id.i, 0,
      Protocol_MessageTraits::retries<ProtocolUDP::C2S_t::Channel_Draw_t>());
    view_need_keyframe = true;
  }

  channel_info_t* find_channel(Protocol_ChannelID_t channel_id) {
    for (auto& channel : channel_info) {
      if (channel.channel_id.i == channel_id.i) {
        return &channel;
      }
    }
    return nullptr;
  }
  const channel_info_t* find_channel(Protocol_ChannelID_t channel_id) const {
    return const_cast<ecps_backend_t*>(this)->find_channel(channel_id);
  }
  // the channel this client streams to, there is at most one
  const channel_info_t* streaming_channel() const {
    for (const auto& channel : channel_info) {
      if (channel.is_streaming) {
        return &channel;
      }
    }
    return nullptr;
  }


  std::vector<channel_list_info_t> available_channels;
  std::unordered_map<Protocol_ChannelID_t::Type, std::vector<session_info_t>> channel_sessions;
  // new ones without their name yet, not in channel_sessions
  arrivals_t<session_info_t> arrivals;
  std::string username_of(std::uint32_t session) const {
    for (const auto& [id, list] : channel_sessions) {
      for (const auto& s : list) {
        if ((std::uint32_t)s.session_id.i == session) {
          return s.username;
        }
      }
    }
    return {};
  }
  void arrivals_tick(std::uint64_t now) {
    auto due = arrivals.tick(now, [this](std::uint32_t channel, const session_info_t& session) {
      auto it = channel_sessions.find((Protocol_ChannelID_t::Type)channel);
      if (it != channel_sessions.end()) {
        it->second.push_back(session);
        notify_sounds.request(notify_sounds_t::join);
      }
    }, [this](const std::string& name) {
      return std::any_of(channel_sessions.begin(), channel_sessions.end(), [&](const auto& c) {
        return std::any_of(c.second.begin(), c.second.end(), [&](const auto& s) { return s.username == name; });
      });
    }, [this](std::uint32_t session) { return !username_of(session).empty(); });
    if (due.leave) {
      notify_sounds.request(notify_sounds_t::leave);
    }
    if (due.stream_start) {
      notify_sounds.request(notify_sounds_t::stream_start);
    }
    if (due.stream_stop) {
      notify_sounds.request(notify_sounds_t::stream_stop);
    }
  }
  bool did_just_join = false; // need manual reset from gui

  // ---- profiles ----------------------------------------------------------------------------------------------
  // a picture (WebP) and a short bio per user, kept by the server with the author key. Asked for only after the
  // server answered the hello (Profile_Query): an older server never answers, and then nothing else is sent. The gui
  // asks who has which profile each frame (profile_of_*), profile_tick sends what is still unknown
  struct profile_t {
    std::uint32_t revision = 0;
    std::string bio;
    std::vector<std::uint8_t> picture;
    bool loaded = false;
    // the newest revision heard of, fetched when it is above the one loaded
    std::uint32_t wanted_revision = 0;
    std::vector<std::uint8_t> partial;
    std::uint32_t partial_revision = 0;
    std::uint64_t asked_ns = 0;
    int tries = 0;
  };
  struct profile_link_t {
    std::uint32_t profile_id = 0;
    bool known = false;
    std::uint64_t asked_ns = 0;
    int tries = 0;
  };
  mutable std::mutex profile_mutex;
  bool profile_server = false;
  int profile_hello_tries = 0;
  std::uint64_t profile_hello_ns = 0;
  std::uint64_t profile_tick_ns = 0;
  std::uint32_t own_profile_id = 0;
  std::unordered_map<std::uint32_t, profile_t> profiles;
  std::unordered_map<std::uint32_t, profile_link_t> profile_sessions;
  std::unordered_map<std::uint64_t, profile_link_t> profile_messages;
  // goes up when a profile arrived, the gui loads its picture again
  std::atomic<std::uint64_t> profile_changes{0};
  // this user's own, from the config. Sent once per connection after the hello, and again when changed
  bool own_profile_set = false;
  bool own_profile_sent = false;
  std::string own_bio;
  std::vector<std::uint8_t> own_picture;

  bool profiles_supported() const {
    std::lock_guard<std::mutex> lock(profile_mutex);
    return profile_server;
  }
  void set_own_profile(std::string bio, std::vector<std::uint8_t> picture) {
    std::lock_guard<std::mutex> lock(profile_mutex);
    if (bio.size() > Protocol::ProfileBioMax) {
      bio.resize(Protocol::ProfileBioMax);
    }
    own_bio = std::move(bio);
    own_picture = std::move(picture);
    own_profile_set = true;
    own_profile_sent = false;
  }
  // a new connection (maybe to another server, whose profiles are numbered its own way) starts over
  void profile_reset() {
    std::lock_guard<std::mutex> lock(profile_mutex);
    profile_server = false;
    profile_hello_tries = 0;
    profile_hello_ns = 0;
    own_profile_id = 0;
    own_profile_sent = false;
    profiles.clear();
    profile_sessions.clear();
    profile_messages.clear();
    profile_changes.fetch_add(1);
  }
  // 0 while unknown or for no profile
  std::uint32_t profile_of_session(std::uint32_t session) {
    std::lock_guard<std::mutex> lock(profile_mutex);
    if (!profile_server) {
      return 0;
    }
    if (session == (std::uint32_t)session_id.i && own_profile_id) {
      return own_profile_id;
    }
    return profile_sessions[session].profile_id;
  }
  std::uint32_t profile_of_message(Protocol_ChannelID_t channel_id, std::uint32_t message_id) {
    std::lock_guard<std::mutex> lock(profile_mutex);
    if (!profile_server) {
      return 0;
    }
    return profile_messages[((std::uint64_t)channel_id.i << 32) | message_id].profile_id;
  }
  // the revision loaded (0 = not yet), and when asked the bio and picture
  std::uint32_t profile_revision(std::uint32_t profile_id, std::string* bio = nullptr, std::vector<std::uint8_t>* picture = nullptr) const {
    std::lock_guard<std::mutex> lock(profile_mutex);
    auto found = profiles.find(profile_id);
    if (found == profiles.end() || !found->second.loaded) {
      return 0;
    }
    if (bio) {
      *bio = found->second.bio;
    }
    if (picture) {
      *picture = found->second.picture;
    }
    return found->second.revision;
  }
  // sessions that left (their id is given to someone else later) forget their profile
  void profile_keep_sessions(const std::unordered_set<std::uint32_t>& present) {
    std::lock_guard<std::mutex> lock(profile_mutex);
    std::erase_if(profile_sessions, [&](const auto& entry) { return !present.contains(entry.first); });
  }
  void on_profile_link(std::uint8_t kind, Protocol_ChannelID_t channel_id, std::uint32_t value, std::uint32_t profile_id, std::uint32_t revision) {
    std::lock_guard<std::mutex> lock(profile_mutex);
    profile_link_t* link = nullptr;
    if (kind == Protocol::ProfileKind_Hello) {
      profile_server = true;
      own_profile_id = profile_id;
    }
    else if (kind == Protocol::ProfileKind_Session) {
      link = &profile_sessions[value];
    }
    else if (kind == Protocol::ProfileKind_Message) {
      link = &profile_messages[((std::uint64_t)channel_id.i << 32) | value];
    }
    if (link) {
      link->known = true;
      link->profile_id = profile_id;
    }
    // someone changed theirs: fetched again only when it is one already seen here. One not seen may be someone who
    // had none before, so those found without a profile are asked again
    if (kind == Protocol::ProfileKind_Data && profile_id && !profiles.contains(profile_id)) {
      auto ask_again = [](auto& links) {
        for (auto& [key, entry] : links) {
          if (entry.known && !entry.profile_id) {
            entry = {};
          }
        }
      };
      ask_again(profile_sessions);
      ask_again(profile_messages);
      return;
    }
    if (!profile_id) {
      return;
    }
    auto& profile = profiles[profile_id];
    if (revision > profile.wanted_revision) {
      profile.wanted_revision = revision;
      profile.tries = 0;
      profile.asked_ns = 0;
    }
  }
  void on_profile_data(std::uint32_t profile_id, std::uint32_t revision, std::uint32_t total, std::uint32_t offset,
    const std::uint8_t* data, std::uint16_t size, std::string bio) {
    if (total > Protocol::ProfilePictureMax || (std::size_t)offset + size > total) {
      return;
    }
    std::lock_guard<std::mutex> lock(profile_mutex);
    auto& profile = profiles[profile_id];
    if (offset == 0) {
      profile.partial.clear();
      profile.partial_revision = revision;
    }
    if (offset != profile.partial.size() || revision != profile.partial_revision) {
      return;
    }
    profile.partial.insert(profile.partial.end(), data, data + size);
    if (profile.partial.size() < total) {
      return;
    }
    profile.picture = std::move(profile.partial);
    profile.partial = {};
    profile.bio = std::move(bio);
    profile.revision = revision;
    profile.wanted_revision = std::max(profile.wanted_revision, revision);
    profile.loaded = true;
    profile.tries = 0;
    profile_changes.fetch_add(1);
  }
  fan::event::task_t profile_tick() {
    if (!connected || !tcp_secure_ready || session_id.i == 0 || !has_author_key) {
      co_return;
    }
    std::uint64_t now = fan::event::now();
    if (now - profile_tick_ns < 250'000'000ull) {
      co_return;
    }
    profile_tick_ns = now;
    std::vector<ProtocolUDP::C2S_t::Profile_Query_t> queries;
    bool upload = false;
    std::string bio;
    std::vector<std::uint8_t> picture;
    {
      std::lock_guard<std::mutex> lock(profile_mutex);
      auto query = [&](std::uint8_t kind, Protocol_ChannelID_t channel_id, std::uint32_t value) {
        ProtocolUDP::C2S_t::Profile_Query_t rest;
        rest.Kind = kind;
        rest.ChannelID = channel_id;
        rest.Value = value;
        queries.push_back(rest);
      };
      // asked again after a while when no answer came (udp), given up after a few
      auto due = [&](auto& entry, std::uint64_t wait_ns) {
        if (entry.tries >= 3 || queries.size() >= 32 || (entry.asked_ns && now - entry.asked_ns < wait_ns)) {
          return false;
        }
        entry.asked_ns = now;
        ++entry.tries;
        return true;
      };
      if (!profile_server) {
        if (profile_hello_tries < 15 && now - profile_hello_ns >= 2'000'000'000ull) {
          profile_hello_ns = now;
          ++profile_hello_tries;
          query(Protocol::ProfileKind_Hello, Protocol_ChannelID_t((std::uint16_t)0), 0);
        }
      }
      else {
        for (auto& [session, link] : profile_sessions) {
          if (!link.known && due(link, 3'000'000'000ull)) {
            query(Protocol::ProfileKind_Session, Protocol_ChannelID_t((std::uint16_t)0), session);
          }
        }
        for (auto& [key, link] : profile_messages) {
          if (!link.known && due(link, 3'000'000'000ull)) {
            query(Protocol::ProfileKind_Message, Protocol_ChannelID_t((std::uint16_t)(key >> 32)), (std::uint32_t)key);
          }
        }
        for (auto& [id, profile] : profiles) {
          if (profile.wanted_revision > profile.revision || (!profile.loaded && profile.wanted_revision)) {
            if (due(profile, 5'000'000'000ull)) {
              query(Protocol::ProfileKind_Data, Protocol_ChannelID_t((std::uint16_t)0), id);
            }
          }
        }
        // only once this server answered the hello: right after switching servers this runs before the new login,
        // and a picture sent then is dropped by the server while it counts as sent
        if (profile_server && own_profile_set && !own_profile_sent) {
          own_profile_sent = true;
          upload = true;
          bio = own_bio;
          picture = own_picture;
        }
      }
    }
    for (const auto& rest : queries) {
      co_await udp_write(0, ProtocolUDP::C2S_t::Profile_Query, rest, nullptr, 0);
    }
    if (!upload) {
      co_return;
    }
    // over tcp, the server said it knows Profile_Set
    auto set = std::make_unique<Protocol_C2S_t::Profile_Set_t>();
    std::memset(set.get(), 0, sizeof(*set));
    set->Total = (std::uint32_t)std::min<std::size_t>(picture.size(), Protocol::ProfilePictureMax);
    set->BioLength = (std::uint16_t)std::min(bio.size(), sizeof(set->Bio));
    std::memcpy(set->Bio, bio.data(), set->BioLength);
    std::uint32_t offset = 0;
    do {
      set->Offset = offset;
      set->Size = (std::uint16_t)std::min<std::size_t>(set->Total - offset, sizeof(set->Data));
      std::memcpy(set->Data, picture.data() + offset, set->Size);
      if (auto sent = co_await ecps_expected(tcp_write(Protocol_C2S_t::Profile_Set, set.get(), sizeof(*set))); !sent) {
        std::lock_guard<std::mutex> lock(profile_mutex);
        own_profile_sent = false;
        co_return;
      }
      offset += set->Size;
    } while (offset < set->Total);
  }

#include "file_transfer.h"

}ecps_backend;