#pragma once

/* Datagrams in and out many at a time (Linux). A stream is thousands of packets a second and each goes to every viewer:
   the system calls for them were most of what the server did.
    - everything waiting on the socket is read with one call (recvmmsg)
    - what is sent while that is handled is collected and goes out with one call (sendmmsg), before the loop waits again.
      The packets of a frame for the same viewer, all of one size, go through the kernel as a single one (UDP_SEGMENT, "GSO"). Each
      viewer gets its packets in the order they were sent
   Elsewhere one call each, as before */

static bool UDP_SendNow(const void *Data, uint16_t Size, NET_addr_t *Address){
  IO_ssize_t r = NET_sendto(&g_pile->udp, Data, Size, Address);
  if(r == Size){
    return true;
  }
  if(r == 0){
    fan::print_throttled("UDP send buffer full, backing off\r\n");
  }
  else{
    fan::print_throttled("[INTERNAL ERROR] NET_sendto failed. wanted " + std::to_string(Size) + " got " + std::to_string(r));
  }
  return false;
}

#if defined(__linux__)

struct udp_batch_t{
  static constexpr uint32_t Max = 256;
  static constexpr uint32_t PacketMax = 2048;
  static constexpr uint32_t SegmentsMax = 48; /* 64 in the kernel, and together under 64 KB */
  static constexpr uint32_t SegmentSizeMax = 1200; /* fits every way it could go, a segment is never cut up */

  struct packet_t{
    uint8_t Data[PacketMax];
    NET_addr_t Address;
    uint16_t Size;
  };
  struct segment_control_t{
    alignas(cmsghdr) char Data[CMSG_SPACE(sizeof(uint16_t))];
  };

  uint8_t *Next(){
    if(Count == Max){
      Flush();
    }
    return Packets[Count].Data;
  }
  void Commit(uint16_t Size, const NET_addr_t& Address){
    Packets[Count].Size = Size;
    Packets[Count].Address = Address;
    ++Count;
  }

  /* one message for each packet, or for each row of packets to one address that can go as one */
  void Flush(){
    uint32_t Messages = 0, Pieces = 0;
    std::array<bool, Max> Taken{};
    for(uint32_t i = 0; i < Count; ++i){
      if(Taken[i]){
        continue;
      }
      auto& First = Packets[i];
      auto& Message = Out[Messages];
      auto& Name = Names[Messages];
      Name = {};
      Name.sin_family = AF_INET;
      Name.sin_port = htons(First.Address.port);
      Name.sin_addr.s_addr = htonl(First.Address.ip);
      Message = {};
      Message.msg_hdr.msg_name = &Name;
      Message.msg_hdr.msg_namelen = sizeof(Name);
      Message.msg_hdr.msg_iov = &Vectors[Pieces];
      uint32_t Segments = 0;
      for(uint32_t j = i; j < Count && Segments < SegmentsMax; ++j){
        auto& Packet = Packets[j];
        if(Taken[j] || Packet.Address.ip != First.Address.ip || Packet.Address.port != First.Address.port){
          continue;
        }
        /* all of the first one's size, only the last may be shorter. Another size ends it: the order stays */
        if(Segments && (!CanSegment || First.Size > SegmentSizeMax || Packet.Size > First.Size)){
          break;
        }
        Taken[j] = true;
        Vectors[Pieces++] = {Packet.Data, Packet.Size};
        ++Segments;
        if(Packet.Size < First.Size){
          break;
        }
      }
      Message.msg_hdr.msg_iovlen = Segments;
      if(Segments > 1){
        auto& Control = Controls[Messages];
        Message.msg_hdr.msg_control = Control.Data;
        Message.msg_hdr.msg_controllen = sizeof(Control.Data);
        auto Head = CMSG_FIRSTHDR(&Message.msg_hdr);
        Head->cmsg_level = IPPROTO_UDP;
        Head->cmsg_type = 103; /* UDP_SEGMENT, not in every libc's headers */
        Head->cmsg_len = CMSG_LEN(sizeof(uint16_t));
        __builtin_memcpy(CMSG_DATA(Head), &First.Size, sizeof(uint16_t));
      }
      ++Messages;
    }
    for(uint32_t Sent = 0; Sent < Messages;){
      int r = sendmmsg(g_pile->udp.fd.fd, &Out[Sent], Messages - Sent, 0);
      if(r > 0){
        Sent += r;
        continue;
      }
      if(errno == EINTR){
        continue;
      }
      /* the first of them could not go: one by one, that also says why. An old kernel or a network card that can't
         take several at once: never again */
      auto& Failed = Out[Sent].msg_hdr;
      if(Failed.msg_iovlen > 1 && (errno == EINVAL || errno == EIO)){
        CanSegment = false;
      }
      auto& To = *(sockaddr_in *)Failed.msg_name;
      NET_addr_t Address;
      Address.ip = ntohl(To.sin_addr.s_addr);
      Address.port = ntohs(To.sin_port);
      for(size_t i = 0; i < Failed.msg_iovlen; ++i){
        UDP_SendNow(Failed.msg_iov[i].iov_base, (uint16_t)Failed.msg_iov[i].iov_len, &Address);
      }
      ++Sent;
    }
    Count = 0;
  }

  /* reads what waits, at most Rounds times InMax, and gives each to f(data, size, address) */
  template <typename F>
  void Receive(uint32_t Rounds, F f){
    for(uint32_t Round = 0; Round < Rounds; ++Round){
      for(uint32_t i = 0; i < InMax; ++i){
        InVectors[i] = {InData[i], sizeof(InData[i])};
        In[i] = {};
        In[i].msg_hdr.msg_name = &InNames[i];
        In[i].msg_hdr.msg_namelen = sizeof(InNames[i]);
        In[i].msg_hdr.msg_iov = &InVectors[i];
        In[i].msg_hdr.msg_iovlen = 1;
      }
      int Got = recvmmsg(g_pile->udp.fd.fd, In, InMax, MSG_DONTWAIT, nullptr);
      if(Got <= 0){
        break;
      }
      Collecting = true;
      for(int i = 0; i < Got; ++i){
        NET_addr_t Address;
        Address.ip = ntohl(InNames[i].sin_addr.s_addr);
        Address.port = ntohs(InNames[i].sin_port);
        f(InData[i], (IO_ssize_t)In[i].msg_len, Address);
      }
      Collecting = false;
      Flush();
      if((uint32_t)Got < InMax){
        break;
      }
    }
  }

  static constexpr uint32_t InMax = 64;
  bool Collecting = false;
  bool CanSegment = true;
  uint32_t Count = 0;
  packet_t Packets[Max];
  mmsghdr Out[Max];
  sockaddr_in Names[Max];
  iovec Vectors[Max];
  segment_control_t Controls[Max];
  uint8_t InData[InMax][0x800];
  mmsghdr In[InMax];
  sockaddr_in InNames[InMax];
  iovec InVectors[InMax];
};
static udp_batch_t g_UdpBatch;

#endif