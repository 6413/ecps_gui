#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <functional>
#include <set>
#include <algorithm>
#include <string>
#include <sstream>
#include <array>
#include <bitset>
#include <vector>
#include <map>
#include <unordered_set>
#if !defined(_WIN32)
  #include <arpa/inet.h>
  #include <netinet/in.h>
  #include <netinet/tcp.h>
  #include <sys/socket.h>
  #include <sys/stat.h>
  #include <unistd.h>
#endif
#include <filesystem> // web_page.h: before the imports, a later include clashes with them

// WITCH EV (the TCP/UDP loop) on libuv everywhere, which fan.event uses anyway: no libev needed on Linux
#define EV_set_backend 1
#include <WITCH/WITCH.h>
#include <WITCH/STR/psh.h>

#include _WITCH_PATH(MEM/MEM.h)
#include _WITCH_PATH(STR/common/common.h)
#include _WITCH_PATH(IO/IO.h)
#include _WITCH_PATH(IO/print.h)
#include _WITCH_PATH(HASH/SHA.h)
#include _WITCH_PATH(RAND/RAND.h)
#include _WITCH_PATH(VEC/VEC.h)
#include _WITCH_PATH(EV/EV.h)
#include _WITCH_PATH(NET/NET.h)
#include _WITCH_PATH(NET/TCP/TCP.h)

import fan.types.vector;
import fan.event.types;
import fan.time;
import fan.print;
import fan.network.crypto;
import fan.network.web_relay;

#include "web_page.h"
#include "password_guard.h"

#include "Base.h"
#include "../client/version.h"

// WITCH's Windows NET backend only defines NET_SOL_SOCKET
#ifndef NET_SO_SNDBUF
  #define NET_SO_SNDBUF SO_SNDBUF
  #define NET_SO_RCVBUF SO_RCVBUF
#endif

// 1 prints the udp status lines below, same switch name as the client. Set it with -Decps_debug_prints=1
#ifndef ecps_debug_prints
  #define ecps_debug_prints 0
#endif

// where host video packets stop on their way through the server, printed every few seconds while any arrive
struct udp_stats_t {
  uint64_t received = 0;
  uint64_t bad_session = 0;
  uint64_t bad_crypto = 0;
  uint64_t bad_channel = 0;
  uint64_t not_host = 0;
  uint64_t stream_accepted = 0;
  uint64_t relayed = 0;
  uint64_t no_viewer_address = 0;
  std::chrono::steady_clock::time_point printed = std::chrono::steady_clock::now();
  uint64_t printed_received = 0;

  void report() {
  #if ecps_debug_prints >= 1
    auto now = std::chrono::steady_clock::now();
    if (now - printed < std::chrono::seconds(3) || received == printed_received) {
      return;
    }
    printed = now;
    printed_received = received;
    fan::print("udp: received", received, "bad_session", bad_session, "bad_crypto", bad_crypto,
      "stream_accepted", stream_accepted, "bad_channel", bad_channel, "not_host", not_host,
      "relayed_to_viewers", relayed, "viewer_without_udp_address", no_viewer_address);
  #endif
  }
}g_udp_stats;

// Voice of each session on its way through, in the log every 30 s while it talks and at once when it starts being
// refused: tells apart a voice that never came here from one that was not passed on
struct voice_stats_t {
  struct entry_t {
    uint64_t came = 0, passed = 0, bad_channel = 0, not_in_voice = 0, no_address = 0;
    uint64_t printed_came = 0, printed_refused = 0;
    std::chrono::steady_clock::time_point printed;
    uint64_t refused() const { return bad_channel + not_in_voice + no_address; }
  };
  std::unordered_map<uint32_t, entry_t> entries;

  entry_t& of(Protocol_SessionID_t session) { return entries[(uint32_t)session.i]; }

  void report(Protocol_SessionID_t session, Protocol_ChannelID_t channel, size_t members) {
    auto& e = of(session);
    auto now = std::chrono::steady_clock::now();
    bool refused = e.refused() != e.printed_refused;
    if (now - e.printed < std::chrono::seconds(refused ? 5 : 30)) {
      return;
    }
    fan::print("voice: session " + std::to_string((uint32_t)session.i) + " channel " + std::to_string((uint32_t)channel.i) + ": " +
      std::to_string(e.came - e.printed_came) + " packets since the last line, passed on " + std::to_string(e.passed) + " in all to " +
      std::to_string(members) + " in the voice chat, refused: wrong channel " + std::to_string(e.bad_channel) + ", not in the voice chat " +
      std::to_string(e.not_in_voice) + ", listener without an address " + std::to_string(e.no_address));
    e.printed = now;
    e.printed_came = e.came;
    e.printed_refused = e.refused();
  }
}g_voice_stats;

#include "udp_batch.h"

template <typename T>
void
UDP_send(
  Protocol_SessionID_t SessionID,
  uint32_t ID,
  const T& Command,
  T CommandData,
  const void* data,
  IO_size_t size
) {
  auto Session = &g_pile->SessionList[SessionID];
#if defined(__linux__)
  uint8_t Own[2048];
  uint8_t* buffer = g_UdpBatch.Collecting ? g_UdpBatch.Next() : Own;
#else
  uint8_t buffer[2048];
#endif
  auto BasePacket = (ProtocolUDP::BasePacket_t*)buffer;
  BasePacket->SessionID = SessionID;
  BasePacket->ID = ID;
  BasePacket->Nonce = Session->UDP.Crypto.send_nonce++;
  BasePacket->Command = Command;
  auto CommandDataPacket = (T*)&BasePacket[1];
  *CommandDataPacket = CommandData;
  auto RestPacket = (uint8_t*)CommandDataPacket + T::dss;
  __builtin_memcpy(RestPacket, data, size);
  uint16_t TotalSize = Session->UDP.Crypto.seal(buffer, sizeof(ProtocolUDP::BasePacket_t), sizeof(ProtocolUDP::BasePacket_t) + T::dss + size, BasePacket->Nonce);
  if (!TotalSize) {
    return;
  }
#if defined(__linux__)
  if (g_UdpBatch.Collecting) {
    g_UdpBatch.Commit(TotalSize, Session->UDP.Address);
    return;
  }
#endif
  UDP_SendNow(buffer, TotalSize, &Session->UDP.Address);
}

static password_guard_t g_PasswordGuard;

#include "state_file.h"
#include "channel.h"

#include "Session.h"
#include "TCPPeer.h"

#include "Link.h"
#include "ScreenShare.h"
#include "FileTransfer.h"
#include "Profile.h"

bool TCP_Seal(NET_TCP_peer_t *peer, const void *Data, uintptr_t Size, std::vector<char> &Out){
  auto PeerData = (TCPMain_PeerData_t *)NET_TCP_GetPeerData(peer, g_pile->extid);
  auto &Crypto = g_pile->SessionList[PeerData->SessionID].TCP.Crypto;
  if(!Crypto.ready){
    return false;
  }
  Out = Crypto.seal((const char *)Data, Size);
  return true;
}

uint32_t TCPMain_state_cb(NET_TCP_peer_t* peer, TCPMain_SockData_t* SockData, TCPMain_PeerData_t* PeerData, uint32_t flag) {
  if (flag & NET_TCP_state_succ_e) {
    TCPPeer::Open(peer);
  }
  else do {
    if (!(flag & NET_TCP_state_init_e)) {
      break;
    }
    TCPPeer::Close(peer);
  } while (0);

  return 0;
}

uint32_t TCPMain_read_cb(
  NET_TCP_peer_t* peer,
  uint8_t* SockData,
  TCPMain_PeerData_t* PeerData,
  NET_TCP_QueuerReference_t QueuerReference,
  uint32_t* type,
  NET_TCP_Queue_t* Queue
) {
  uint8_t* ReadData;
  uintptr_t ReadSize;
  uint8_t _EventReadBuffer[4096];
  switch (*type) {
  case NET_TCP_QueueType_DynamicPointer: {
    ReadData = (uint8_t*)Queue->DynamicPointer.ptr;
    ReadSize = Queue->DynamicPointer.size;
    break;
  }
  case NET_TCP_QueueType_PeerEvent: {
    IO_fd_t peer_fd;
    EV_event_get_fd(&peer->event, &peer_fd);
    IO_ssize_t len = IO_read(&peer_fd, _EventReadBuffer, sizeof(_EventReadBuffer));
    if (len < 0) {
      NET_TCP_CloseHard(peer);
      return NET_TCP_EXT_PeerIsClosed_e;
    }
    ReadData = _EventReadBuffer;
    ReadSize = len;
    break;
  }
  case NET_TCP_QueueType_CloseHard: {
    return 0;
  }
  default: {
    WriteError("*type %lx\r\n", *type);
    __abort();
  }
  }
  std::vector<char> Plain;
  auto& TCPCrypto = g_pile->SessionList[PeerData->SessionID].TCP.Crypto;
  if (TCPCrypto.ready) {
    if (!TCPCrypto.open((const char*)ReadData, ReadSize, Plain)) {
      NET_TCP_CloseHard(peer);
      return NET_TCP_EXT_PeerIsClosed_e;
    }
    ReadData = (uint8_t*)Plain.data();
    ReadSize = Plain.size();
  }
  NET_TCP_UpdatePeerTimer(peer->parent->listener, peer->parent, peer);
  g_pile->SessionList[PeerData->SessionID].HeardAt = EV_nowi(&g_pile->listener);
  auto IsBodyless = [PeerData] {
    return PeerData->state == PeerState_Waitting_Data_e &&
      Protocol_C2S.NA(((ProtocolBasePacket_t*)PeerData->Buffer)->Command)->m_DSS == 0;
  };
  for (uintptr_t iSize = 0; iSize < ReadSize || IsBodyless();) {
    switch (PeerData->state) {
    case PeerState_Idle_e: {
      PeerData->iBuffer = 0;
      PeerData->Buffer = A_resize(0, sizeof(ProtocolBasePacket_t));
      PeerData->state = PeerState_Waitting_BasePacket_e;
      break;
    }
    case PeerState_Waitting_BasePacket_e: {
      uintptr_t size = ReadSize - iSize;
      uintptr_t needed_size = sizeof(ProtocolBasePacket_t) - PeerData->iBuffer;
      if (size > needed_size) {
        size = needed_size;
      }
      __builtin_memcpy(&PeerData->Buffer[PeerData->iBuffer], &ReadData[iSize], size);
      iSize += size;
      PeerData->iBuffer += size;
      if (PeerData->iBuffer == sizeof(ProtocolBasePacket_t)) {

        auto BasePacket = (ProtocolBasePacket_t*)PeerData->Buffer;
        //WriteInformation("Received packet: ID=%u, Command=%u, Max=%u\r\n", 
        //BasePacket->ID, BasePacket->Command, Protocol_C2S_t::GetMemberAmount());
        if (BasePacket->Command >= Protocol_C2S_t::GetMemberAmount()) {
          TWriteErrorClient("BasePacket->Command >= Protocol_C2S_t::GetMemberAmount()\r\n");
          TWriteErrorClient("Command: %u, Max: %u\r\n", BasePacket->Command, Protocol_C2S_t::GetMemberAmount());
          A_resize(PeerData->Buffer, 0);
          PeerData->state = PeerState_Idle_e;
          NET_TCP_CloseHard(peer);
          return NET_TCP_EXT_PeerIsClosed_e;
        }
        if (!TCPCrypto.ready && BasePacket->Command != Protocol_C2S_t::KeyExchange) {
          A_resize(PeerData->Buffer, 0);
          PeerData->state = PeerState_Idle_e;
          NET_TCP_CloseHard(peer);
          return NET_TCP_EXT_PeerIsClosed_e;
        }
        PeerData->Buffer = A_resize(PeerData->Buffer, sizeof(ProtocolBasePacket_t) + Protocol_C2S.NA(BasePacket->Command)->m_DSS);
        PeerData->state = PeerState_Waitting_Data_e;
      }
      break;
    }
    case PeerState_Waitting_Data_e: {
      auto BasePacket = (ProtocolBasePacket_t*)PeerData->Buffer;
      uintptr_t TotalSize = sizeof(ProtocolBasePacket_t) + Protocol_C2S.NA(BasePacket->Command)->m_DSS;
      uintptr_t size = ReadSize - iSize;
      uintptr_t needed_size = TotalSize - PeerData->iBuffer;
      if (size > needed_size) {
        size = needed_size;
      }
      __builtin_memcpy(&PeerData->Buffer[PeerData->iBuffer], &ReadData[iSize], size);
      iSize += size;
      PeerData->iBuffer += size;
      if (PeerData->iBuffer == TotalSize) {
        auto RestPacket = (uint8_t*)BasePacket + sizeof(ProtocolBasePacket_t);

        // lets preget things
        auto SessionID = PeerData->SessionID;
        auto Session = &g_pile->SessionList[SessionID];

        switch (BasePacket->Command) {
#include "ReadDone.h"
        default: {
          __unreachable();
        }
        }
      }
      break;
    }
    default: {
      __unreachable();
    }
    }
    continue;
  StateDone_gt:
    A_resize(PeerData->Buffer, 0);
    PeerData->state = PeerState_Idle_e;
  }
  return 0;
}

bool CompareCommand(const uint8_t* Command, uintptr_t* iCommand, uintptr_t CommandSize, const void* Str) {
  for (; *iCommand < CommandSize; (*iCommand)++) {
    if (!STR_ischar_blank(Command[*iCommand])) {
      break;
    }
  }
  uintptr_t StrSize = MEM_cstrlen(Str);
  if (StrSize != CommandSize) {
    return 0;
  }
  if (STR_ncasecmp(&Command[*iCommand], Str, StrSize)) {
    return 0;
  }
  return 1;
}

bool GetNextArgument(const uint8_t* Command, uintptr_t* iCommand, uintptr_t CommandSize) {
  for (; *iCommand < CommandSize; (*iCommand)++) {
    if (!STR_ischar_blank(Command[*iCommand])) {
      break;
    }
  }
  for (; *iCommand < CommandSize; (*iCommand)++) {
    if (STR_ischar_blank(Command[*iCommand])) {
      break;
    }
  }
  for (; *iCommand < CommandSize; (*iCommand)++) {
    if (!STR_ischar_blank(Command[*iCommand])) {
      return 1;
    }
  }
  return 0;
}

uintptr_t GetSizeOfArgument(const uint8_t* Command, uintptr_t* iCommand, uintptr_t CommandSize) {
  uintptr_t iCommandLocal = *iCommand;
  for (; iCommandLocal < CommandSize; iCommandLocal++) {
    if (STR_ischar_blank(Command[iCommandLocal])) {
      return iCommandLocal - *iCommand;
    }
  }
  return iCommandLocal - *iCommand;
}

void ProcessInput(uint8_t* Input, uintptr_t InputSize) {
  uintptr_t iCommand = 0;
  uintptr_t CommandSize = GetSizeOfArgument(Input, &iCommand, InputSize);
  if (CompareCommand(Input, &iCommand, CommandSize, "help")) {
    WriteInformation("commands:\r\n"
      "help - shows this\r\n"
    );
  }
  else {
    WriteInformation("failed to find command type help\r\n");
  }
}

bool IsInputLineDone(uint8_t** buffer, uintptr_t* size) {
  for (uintptr_t i = 0; i < *size; i++) {
    if ((*buffer)[i] == 0x7f || (*buffer)[i] == 0x08) {
      if (g_pile->InputSize) {
        g_pile->InputSize--;
      }
      continue;
    }
    if ((*buffer)[i] == '\n' || (*buffer)[i] == '\r') {
      if ((*buffer)[i] == '\r') {
        WriteInformation("\r\n");
      }
      *buffer += i + 1;
      *size -= i + 1;
      return 1;
    }
    // a longer line is cut, nothing said it ends
    if (g_pile->InputSize < sizeof(g_pile->Input)) {
      g_pile->Input[g_pile->InputSize++] = (*buffer)[i];
    }
  }
  return 0;
}

void evio_stdin_cb(EV_t* listener, EV_event_t* evio_stdin, uint32_t flag) {
  IO_fd_t event_fd;
  EV_event_get_fd(evio_stdin, &event_fd);

  uint8_t _buffer[0x1000];
  uint8_t* buffer = _buffer;
  IO_ssize_t size;
  size = IO_read(&event_fd, buffer, sizeof(_buffer));
  if (size <= 0) {
    // stdin closed/unreadable (no console, redirected, debugger)
  #if !defined(_WIN32)
    // a closed stdin stays readable, the event would fire again forever
    EV_event_stop(listener, evio_stdin);
  #endif
    // the WITCH EV backend can't stop a tty event on Windows (aborts), so just ignore it there
    return;
  }
  while (1) {
    if (!IsInputLineDone(&buffer, (uintptr_t*)&size)) {
      return;
    }
    ProcessInput(g_pile->Input, g_pile->InputSize);
    g_pile->InputSize = 0;
  }
}

struct recovery_request_t {
  uint16_t sequence;
  uint16_t missing_count;
};

void request_missing_from_host(Protocol_SessionID_t host_session_id, Protocol_ChannelID_t channel_id, ScreenShare_FrameTracker_t& frame) {
  uint8_t request_buffer[sizeof(recovery_request_t) + 512 * sizeof(uint16_t)];
  auto req = (recovery_request_t*)request_buffer;
  auto missing = (uint16_t*)(req + 1);
  req->sequence = frame.Sequence;
  req->missing_count = 0;
  for (uint16_t i = 0; i < frame.Expected && req->missing_count < 512; ++i) {
    if (!frame.Got[i]) {
      missing[req->missing_count++] = i;
    }
  }
  if (!req->missing_count) {
    return;
  }
  ProtocolUDP::S2C_t::Channel_ScreenShare_RecoveryRequest_t rest;
  rest.ChannelID = channel_id;
  UDP_send(host_session_id, 0, ProtocolUDP::S2C_t::Channel_ScreenShare_RecoveryRequest,
    rest, request_buffer, sizeof(recovery_request_t) + req->missing_count * sizeof(uint16_t));
}

void track_server_packet(Protocol_SessionID_t host_session_id,
  Protocol_ChannelID_t channel_id,
  uint16_t sequence,
  uint16_t current,
  uint16_t possible) {
  auto ChannelData = (Channel_ScreenShare_Data_t*)g_pile->ChannelList[channel_id].Buffer;
  uint64_t now = EV_nowi(&g_pile->listener);

  // host_session_id is whoever sent the packet, every sender has frames of its own
  auto& stream = ChannelData->Streams[(uint32_t)host_session_id.i];
  auto& frame = stream.Frames[sequence % stream.Frames.size()];
  if (frame.Sequence != sequence) {
    frame = {};
    frame.Sequence = sequence;
    frame.LastRequestAt = now;
  }
  if (current == 0) {
    frame.Expected = possible;
  }
  if (current < frame.Got.size() && !frame.Got[current]) {
    frame.Got.set(current);
    ++frame.Received;
  }

  for (auto& f : stream.Frames) {
    bool incomplete = f.Sequence != (uint16_t)-1 && f.Expected && f.Received < f.Expected;
    if (incomplete && f.Requests < 3 && now - f.LastRequestAt > 30000000ULL && f.Sequence != sequence) {
      request_missing_from_host(host_session_id, channel_id, f);
      f.LastRequestAt = now;
      ++f.Requests;
    }
  }
}

// One who came back after the network was gone: the connection from before still counts as there until its silence is
// noticed (TCPPeer.h), and they stood in the channel twice for 20 s. The same install's that sent nothing for a while is
// closed at once. The version before an update still sends each second and stays until it goes by itself
static void close_silent_before(Protocol_SessionID_t SessionID) {
  constexpr uint64_t Silent = 3'000'000'000ULL;
  uint64_t Now = EV_nowi(&g_pile->listener);
  std::vector<NET_TCP_peer_t*> gone;
  ForEachConnectedSession([&](NET_TCP_peer_t* peer, Protocol_SessionID_t Other) {
    auto& other = g_pile->SessionList[Other];
    if (Other != SessionID && other.HasAuthorKey && other.AuthorHash == g_pile->SessionList[SessionID].AuthorHash &&
      Now - other.HeardAt > Silent) {
      gone.push_back(peer);
    }
  });
  for (auto* peer : gone) {
    NET_TCP_CloseHard(peer);
  }
  if (!gone.empty()) {
    fan::print("someone came back, closed their silent connections from before:", gone.size());
  }
}

static constexpr IO_ssize_t UdpPacketMax = 0x800;

// handles one datagram, false when it may have been an empty read of a socket with nothing more
static bool udp_handle(uint8_t* buffer, IO_ssize_t size, const NET_addr_t& dstaddr) {
  ++g_udp_stats.received;
  g_udp_stats.report();
  if (size == UdpPacketMax) {
    fan::print_throttled("udp packet too big, dropping\r\n");
    return true;
  }

  if ((uintptr_t)size < sizeof(ProtocolUDP::BasePacket_t)) {
    // nothing says whether an empty read is an empty datagram or an empty socket, the event fires again if there is more
    if (size == 0) {
      return false;
    }
    WriteInformation("invalid packet came\n");
    return true;
  }

  auto BasePacket = (ProtocolUDP::BasePacket_t*)buffer;
  auto SessionID = BasePacket->SessionID;
  if (Session::IsInvalid(SessionID) == true) {
    ++g_udp_stats.bad_session;
    return true;
  }
  auto Session = &g_pile->SessionList[SessionID];
  size = Session->UDP.Crypto.open(buffer, sizeof(ProtocolUDP::BasePacket_t), size, BasePacket->Nonce);
  if (!size) {
    ++g_udp_stats.bad_crypto;
    return true;
  }
  Session->HeardAt = EV_nowi(&g_pile->listener);

  switch (BasePacket->Command) {
  case ProtocolUDP::C2S_t::KeepAlive: {

    g_pile->SessionList[SessionID].UDP.Address = dstaddr;

    UDP_send(BasePacket->SessionID, 0, ProtocolUDP::S2C_t::KeepAlive, {}, 0, 0);

    break;
  }
  case ProtocolUDP::C2S_t::Channel_ScreenShare_Host_StreamData: {
    auto RestPacket = (ProtocolUDP::C2S_t::Channel_ScreenShare_Host_StreamData_t*)&BasePacket[1];
    IO_size_t RestPacketSize = size - sizeof(ProtocolUDP::BasePacket_t);
    if (RestPacketSize < sizeof(*RestPacket)) {
      break;
    }
    if (IsAnythingInvalid(SessionID, RestPacket->ChannelID, RestPacket->ChannelSessionID) == true) {
      ++g_udp_stats.bad_channel;
      return true;
    }
    /* any member can share into the channel, the sender is the source of what it sends */

    auto StreamData = (uint8_t*)&RestPacket[1];
    IO_size_t StreamSize = size - (StreamData - buffer);

    // the header is read below, a shorter packet would have it come from whatever was in the buffer before
    if (StreamSize < sizeof(ScreenShare_StreamHeader_Body_t)) {
      break;
    }
    auto Body = (ScreenShare_StreamHeader_Body_t*)StreamData;
    uint16_t current = Body->GetCurrent();
    uint16_t sequence = Body->GetSequence();
    if (current == 0 && StreamSize < sizeof(ScreenShare_StreamHeader_Head_t)) {
      break;
    }
    ++g_udp_stats.stream_accepted;

    uint16_t possible = 0;
    if (current == 0) {
      auto Head = (ScreenShare_StreamHeader_Head_t*)StreamData;
      possible = Head->GetPossible();
    }

    ScreenShare_SetStreamer(RestPacket->ChannelID, SessionID, true, false);
    track_server_packet(SessionID, RestPacket->ChannelID, sequence, current, possible);

    ScreenShare_StreamPacket(RestPacket->ChannelID, SessionID, StreamData, StreamSize);
    break;
  }
  case ProtocolUDP::C2S_t::Channel_ScreenShare_Host_AudioData: {
    auto RestPacket = (ProtocolUDP::C2S_t::Channel_ScreenShare_Host_AudioData_t*)&BasePacket[1];
    IO_size_t RestPacketSize = size - sizeof(ProtocolUDP::BasePacket_t);
    if (RestPacketSize < sizeof(*RestPacket) + sizeof(ScreenShare_AudioHeader_t)) {
      break;
    }
    if (IsAnythingInvalid(SessionID, RestPacket->ChannelID, RestPacket->ChannelSessionID) == true) {
      break;
    }
    auto AudioData = (uint8_t*)&RestPacket[1];
    ScreenShare_AudioPacket(RestPacket->ChannelID, SessionID, AudioData, size - (AudioData - buffer));
    break;
  }
  case ProtocolUDP::C2S_t::Channel_Voice_Data: {
    auto RestPacket = (ProtocolUDP::C2S_t::Channel_Voice_Data_t*)&BasePacket[1];
    IO_size_t RestPacketSize = size - sizeof(ProtocolUDP::BasePacket_t);
    if (RestPacketSize < sizeof(*RestPacket)) {
      break;
    }
    if (IsAnythingInvalid(SessionID, RestPacket->ChannelID, RestPacket->ChannelSessionID) == true) {
      ++g_voice_stats.of(SessionID).came;
      ++g_voice_stats.of(SessionID).bad_channel;
      g_voice_stats.report(SessionID, RestPacket->ChannelID, 0);
      break;
    }
    auto VoiceData = (uint8_t*)&RestPacket[1];
    ScreenShare_VoicePacket(RestPacket->ChannelID, SessionID, VoiceData, size - (VoiceData - buffer));
    break;
  }
  case ProtocolUDP::C2S_t::Channel_Voice_Feedback: {
    auto RestPacket = (ProtocolUDP::C2S_t::Channel_Voice_Feedback_t*)&BasePacket[1];
    IO_size_t RestPacketSize = size - sizeof(ProtocolUDP::BasePacket_t);
    if (RestPacketSize < sizeof(*RestPacket)) {
      break;
    }
    if (IsAnythingInvalid(SessionID, RestPacket->ChannelID, RestPacket->ChannelSessionID) == true) {
      break;
    }
    ScreenShare_VoiceFeedback(RestPacket->ChannelID, SessionID, *RestPacket);
    break;
  }
  case ProtocolUDP::C2S_t::Channel_Chat_Probe: {
    auto RestPacket = (ProtocolUDP::C2S_t::Channel_Chat_Probe_t*)&BasePacket[1];
    IO_size_t RestPacketSize = size - sizeof(ProtocolUDP::BasePacket_t);
    if (RestPacketSize < sizeof(*RestPacket)) {
      break;
    }
    if (IsAnythingInvalid(SessionID, RestPacket->ChannelID, RestPacket->ChannelSessionID) == true) {
      break;
    }
    ScreenShare_ChatProbe(RestPacket->ChannelID, SessionID);
    break;
  }
  case ProtocolUDP::C2S_t::Channel_Rename: {
    auto RestPacket = (ProtocolUDP::C2S_t::Channel_Rename_t*)&BasePacket[1];
    IO_size_t RestPacketSize = size - sizeof(ProtocolUDP::BasePacket_t);
    if (RestPacketSize < sizeof(*RestPacket)) {
      break;
    }
    if (IsAnythingInvalid(SessionID, RestPacket->ChannelID, RestPacket->ChannelSessionID) == true) {
      break;
    }
    auto Channel = &g_pile->ChannelList[RestPacket->ChannelID];
    if (Channel->Type != Protocol::ChannelType_ScreenShare_e) {
      break;
    }
    auto ChannelData = (Channel_ScreenShare_Data_t*)Channel->Buffer;
    /* only the host names it */
    if (ChannelData->HostSessionID != SessionID) {
      break;
    }
    /* up to the first control character, no leading or trailing spaces */
    char Title[sizeof(ChannelData->Title)] = {};
    size_t Length = 0;
    for (size_t i = 0; i < sizeof(RestPacket->Name) && Length < sizeof(Title) - 1; i++) {
      unsigned char c = (unsigned char)RestPacket->Name[i];
      if (c < 0x20 || c == 0x7f) {
        break;
      }
      if (c == ' ' && Length == 0) {
        continue;
      }
      Title[Length++] = (char)c;
    }
    while (Length && Title[Length - 1] == ' ') {
      Title[--Length] = 0;
    }
    if (std::strcmp(Title, ChannelData->Title) == 0) {
      break;
    }
    std::memcpy(ChannelData->Title, Title, sizeof(Title));
    Channel_Save();
    Channel_BroadcastChannelList();
    break;
  }
  case ProtocolUDP::C2S_t::Channel_Delete: {
    auto RestPacket = (ProtocolUDP::C2S_t::Channel_Delete_t*)&BasePacket[1];
    IO_size_t RestPacketSize = size - sizeof(ProtocolUDP::BasePacket_t);
    if (RestPacketSize < sizeof(*RestPacket)) {
      break;
    }
    if (IsAnythingInvalid(SessionID, RestPacket->ChannelID, RestPacket->ChannelSessionID) == true) {
      break;
    }
    auto Channel = &g_pile->ChannelList[RestPacket->ChannelID];
    if (Channel->Type != Protocol::ChannelType_ScreenShare_e) {
      break;
    }
    /* only the host deletes it. A second copy of the packet finds the channel gone and is dropped above */
    if (((Channel_ScreenShare_Data_t*)Channel->Buffer)->HostSessionID != SessionID) {
      break;
    }
    Channel_Delete(RestPacket->ChannelID);
    break;
  }
  case ProtocolUDP::C2S_t::Channel_Link_Set: {
    auto RestPacket = (ProtocolUDP::C2S_t::Channel_Link_Set_t*)&BasePacket[1];
    IO_size_t RestPacketSize = size - sizeof(ProtocolUDP::BasePacket_t);
    if (RestPacketSize < sizeof(*RestPacket)) {
      break;
    }
    if (IsAnythingInvalid(SessionID, RestPacket->ChannelID, RestPacket->ChannelSessionID) == true) {
      break;
    }
    Link_Set(SessionID, RestPacket->ChannelID, RestPacket->Key, RestPacket->On != 0);
    break;
  }
  case ProtocolUDP::C2S_t::Channel_Remove: {
    auto RestPacket = (ProtocolUDP::C2S_t::Channel_Remove_t*)&BasePacket[1];
    IO_size_t RestPacketSize = size - sizeof(ProtocolUDP::BasePacket_t);
    if (RestPacketSize < sizeof(*RestPacket)) {
      break;
    }
    if (IsAnythingInvalid(SessionID, RestPacket->ChannelID, RestPacket->ChannelSessionID) == true) {
      break;
    }
    ScreenShare_Remove(RestPacket->ChannelID, SessionID, RestPacket->Target);
    break;
  }
  case ProtocolUDP::C2S_t::Session_AuthorKey: {
    auto RestPacket = (ProtocolUDP::C2S_t::Session_AuthorKey_t*)&BasePacket[1];
    IO_size_t RestPacketSize = size - sizeof(ProtocolUDP::BasePacket_t);
    if (RestPacketSize < sizeof(*RestPacket)) {
      break;
    }
    // only a keyed hash is kept and saved, the key itself never leaves this message
    std::array<uint8_t, 32> Hash;
    if (fan::network::crypto::hkdf(RestPacket->Key, sizeof(RestPacket->Key),
      g_pile->StaticPrivate.data(), g_pile->StaticPrivate.size(), "ecps chat author", Hash.data(), Hash.size())) {
      bool New = !Session->HasAuthorKey || Session->AuthorHash != Hash;
      Session->AuthorHash = Hash;
      Session->HasAuthorKey = true;
      // it comes again each second: the one before may have become silent only now
      uint64_t Now = EV_nowi(&g_pile->listener);
      if (New) {
        Session->AuthorAt = Now;
      }
      if (Now - Session->AuthorAt < 10'000'000'000ULL) {
        close_silent_before(SessionID);
      }
      if (New && Channel_AuthorKnown(SessionID)) {
        Channel_BroadcastChannelList();
      }
      // it was in a channel before it was known who it is
      for (auto nr = Session->ChannelList.GetNodeFirst(); New && nr != Session->ChannelList.dst;) {
        auto n = Session->ChannelList.GetNodeByReference(nr);
        if (Channel_IsSecondOfOne(n->data.ChannelID, SessionID)) {
          Channel_BroadcastSessionList(n->data.ChannelID);
        }
        nr = n->NextNodeReference;
      }
    }
    break;
  }
  case ProtocolUDP::C2S_t::Profile_Query: {
    auto RestPacket = (ProtocolUDP::C2S_t::Profile_Query_t*)&BasePacket[1];
    IO_size_t RestPacketSize = size - sizeof(ProtocolUDP::BasePacket_t);
    if (RestPacketSize < sizeof(*RestPacket)) {
      break;
    }
    Profile_Query(SessionID, RestPacket->Kind, RestPacket->ChannelID, RestPacket->Value);
    break;
  }
  case ProtocolUDP::C2S_t::Channel_Chat_Change: {
    auto RestPacket = (ProtocolUDP::C2S_t::Channel_Chat_Change_t*)&BasePacket[1];
    IO_size_t RestPacketSize = size - sizeof(ProtocolUDP::BasePacket_t);
    if (RestPacketSize < sizeof(*RestPacket)) {
      break;
    }
    if (IsAnythingInvalid(SessionID, RestPacket->ChannelID, RestPacket->ChannelSessionID) == true) {
      break;
    }
    ScreenShare_ChatChange(RestPacket->ChannelID, SessionID, RestPacket->MessageId, RestPacket->Text, RestPacket->Length);
    break;
  }
  case ProtocolUDP::C2S_t::Channel_Draw: {
    auto RestPacket = (ProtocolUDP::C2S_t::Channel_Draw_t*)&BasePacket[1];
    IO_size_t RestPacketSize = size - sizeof(ProtocolUDP::BasePacket_t);
    if (RestPacketSize < sizeof(*RestPacket)) {
      break;
    }
    if (IsAnythingInvalid(SessionID, RestPacket->ChannelID, RestPacket->ChannelSessionID) == true) {
      break;
    }
    ScreenShare_Draw(RestPacket->ChannelID, SessionID, *RestPacket);
    break;
  }
  case ProtocolUDP::C2S_t::Channel_ScreenShare_RecoveryRequest: {
    auto RestPacket = (ProtocolUDP::C2S_t::Channel_ScreenShare_RecoveryRequest_t*)&BasePacket[1];
    IO_size_t RestPacketSize = size - sizeof(ProtocolUDP::BasePacket_t);
    if (RestPacketSize < sizeof(*RestPacket)) {
      break;
    }

    if (IsAnythingInvalid(SessionID, RestPacket->ChannelID, RestPacket->ChannelSessionID) == true) {
      break;
    }

    auto recovery_data = (uint8_t*)&RestPacket[1];
    IO_size_t recovery_size = size - (recovery_data - buffer);

    if (recovery_size < sizeof(recovery_request_t)) {
      break;
    }

    auto req = (recovery_request_t*)recovery_data;

    if (recovery_size < sizeof(recovery_request_t) + req->missing_count * sizeof(uint16_t)) {
      break;
    }

    auto missing_indices = (uint16_t*)(req + 1);

    ProcessRecoveryRequest(SessionID, RestPacket->ChannelID, req->sequence, missing_indices, req->missing_count);

    break;
  }
  }
  return true;
}

#if !defined(__linux__)
static bool udp_read_one() {
  uint8_t buffer[UdpPacketMax];
  NET_addr_t dstaddr;
  IO_ssize_t size = NET_recvfrom(&g_pile->udp, buffer, sizeof(buffer), &dstaddr);
  return size >= 0 && udp_handle(buffer, size, dstaddr);
}
#endif

void evio_udp_cb(EV_t* listener, EV_event_t* evio_udp, uint32_t flag) {
  // a stream is hundreds of packets a second, one loop iteration per packet would be most of the work.
  // The limit lets tcp and the timers run between bursts
#if defined(__linux__)
  g_UdpBatch.Receive(4, udp_handle);
#else
  for (uint32_t i = 0; i < 64 && udp_read_one(); ++i) {}
#endif
}

int main(int argc, char** argv) {
  fan::print(std::string("ecps server v") + ecps_version);
  std::fflush(stdout); // into a file or a pipe it would wait for a full buffer: an update looks for this line
  uint16_t port = 43254;
  if (argc != 2) {
    fan::print("usage:a.exe <port number>");
    fan::print("defaulting to port:", port);
  }
  else {
    int given = std::atoi(argv[1]);
    if (given <= 0 || given > 65535) {
      fan::print("not a port number:", argv[1]);
      return 1;
    }
    port = (uint16_t)given;
  }

  g_pile = new pile_t;

  sint32_t err;

  RAND_hard_ram(g_pile->ServerRandom, sizeof(g_pile->ServerRandom));

  if (std::string key_error; !fan::network::crypto::load_or_create_key("ecps_server.key", g_pile->StaticPrivate, g_pile->StaticPublic, &key_error)) {
    fan::print("failed to load or create ecps_server.key:", key_error);
    std::exit(1);
  }
  fan::print("server key:", fan::network::crypto::to_hex(g_pile->StaticPublic.data(), g_pile->StaticPublic.size()));

  Channel_Load();
  Profile_Load();

  EV_open(&g_pile->listener);
  State_Open(g_pile->listener.loop);

  EV_event_t evio_stdin;
  IO_fd_t fd_stdin;
  IO_fd_set(&fd_stdin, FD_IN);
  EV_event_init_fd(&evio_stdin, &fd_stdin, evio_stdin_cb, EV_READ);
  /* commands come from a terminal or a pipe. Under systemd stdin is /dev/null, which libuv (WITCH EV) can't poll:
     watching it aborted the server at start */
  bool stdin_pollable = true;
#if defined(_WIN32)
  // only a console: the read of anything else (a pipe, no input at all) aborted the server at its first event
  DWORD console_mode;
  stdin_pollable = GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &console_mode) != 0;
#else
  {
    struct stat stdin_stat;
    stdin_pollable = isatty(0) || (fstat(0, &stdin_stat) == 0 &&
      (S_ISFIFO(stdin_stat.st_mode) || S_ISSOCK(stdin_stat.st_mode)));
  }
#endif
  if (stdin_pollable) {
    EV_event_start(&g_pile->listener, &evio_stdin);
  }

  if (NET_socket2(NET_AF_INET, NET_SOCK_DGRAM | NET_SOCK_NONBLOCK, NET_IPPROTO_UDP, &g_pile->udp) < 0) {
    WriteInformation("failed to create udp socket %lx\r\n", g_pile->udp);
    std::exit(1);
  }

  if (NET_setsockopt(&g_pile->udp, NET_SOL_SOCKET, NET_SO_SNDBUF, 8388608) < 0) {
    WriteInformation("Failed to set SO_SNDBUF\r\n");
  }

  if (NET_setsockopt(&g_pile->udp, NET_SOL_SOCKET, NET_SO_RCVBUF, 8388608) < 0) {
    WriteInformation("Failed to set SO_RCVBUF\r\n");
  }
#if defined(__linux__)
  // past the limit when run as root. Linux says yes and gives less otherwise, and doubles what it gives
  {
    int wanted = 8388608, given = 0;
    socklen_t given_size = sizeof(given);
    setsockopt(g_pile->udp.fd.fd, SOL_SOCKET, SO_RCVBUFFORCE, &wanted, sizeof(wanted));
    setsockopt(g_pile->udp.fd.fd, SOL_SOCKET, SO_SNDBUFFORCE, &wanted, sizeof(wanted));
    if (getsockopt(g_pile->udp.fd.fd, SOL_SOCKET, SO_RCVBUF, &given, &given_size) == 0 && given / 2 < 1 << 20) {
      fan::print("only", given / 2048, "KB of room for datagrams, packets can get lost here. More: sudo sysctl -w net.core.rmem_max=8388608");
    }
  }
#endif

  NET_addr_t udpaddr;
  udpaddr.ip = NET_INADDR_ANY;
  udpaddr.port = port;
  err = NET_bind(&g_pile->udp, &udpaddr);
  if (err) {
    WriteInformation("udp bind error %ld (is another server already using port %u?)\r\n", err, (unsigned)port);
    std::exit(1);
  }

  EV_event_t evio_udp;
  EV_event_init_socket(&evio_udp, &g_pile->udp, evio_udp_cb, EV_READ);
  EV_event_start(&g_pile->listener, &evio_udp);

  g_pile->TCP = NET_TCP_alloc(&g_pile->listener);
  g_pile->TCP->ssrcaddr.port = port;

  g_pile->extid = NET_TCP_EXT_new(g_pile->TCP, sizeof(TCPMain_SockData_t), sizeof(TCPMain_PeerData_t));
  TCPMain_SockData_t* SockData = (TCPMain_SockData_t*)NET_TCP_GetSockData(g_pile->TCP, g_pile->extid);

  NET_TCP_layer_state_open(g_pile->TCP, g_pile->extid, (NET_TCP_cb_state_t)TCPMain_state_cb);
  SockData->ReadLayerID = NET_TCP_layer_read_open(g_pile->TCP, g_pile->extid, (NET_TCP_cb_read_t)TCPMain_read_cb, A_resize, 0, 0);

  NET_TCP_open(g_pile->TCP);
  err = NET_TCP_listen(g_pile->TCP);
  if (err) {
    WriteInformation("listen error %ld (is another server already using port %u?)\r\n", err, (unsigned)port);
    std::exit(1);
  }
  EV_event_start(&g_pile->listener, &g_pile->TCP->ev);

  // the web page ships with the server and runs with it
  web_page::start(g_pile->listener.loop, port, argv[0]);

  g_pile->InputSize = 0;

  EV_start(&g_pile->listener);
  return 0;
}
