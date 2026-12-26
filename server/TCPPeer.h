namespace TCPPeer{

/* A connection whose other end vanished (a Wi-Fi or router that hung, a computer that lost power) says no goodbye. The
  system kept trying for about 15 minutes, and its user stood in the channel twice after coming back. Now it is closed
  after this long without an answer: by data nobody confirmed (user timeout), or by probes when nothing was sent */
constexpr int SilentCloseMs = 20000;

void CloseWhenSilent(NET_TCP_peer_t *peer){
#if defined(__linux__)
  int fd = NET_TCP_gsfp(peer).fd.fd;
  int on = 1, idle = 10, every = 5, tries = 2;
  unsigned int limit = SilentCloseMs;
  bool ok = setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on)) == 0;
  ok = setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle)) == 0 && ok;
  ok = setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &every, sizeof(every)) == 0 && ok;
  ok = setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &tries, sizeof(tries)) == 0 && ok;
  ok = setsockopt(fd, IPPROTO_TCP, TCP_USER_TIMEOUT, &limit, sizeof(limit)) == 0 && ok;
  if(!ok){
    fan::print("a connection's silence limit could not be set");
  }
#endif
}

void Open(NET_TCP_peer_t *peer){
  auto SockData = (TCPMain_SockData_t *)NET_TCP_GetSockData(g_pile->TCP, g_pile->extid);
  auto PeerData = (TCPMain_PeerData_t *)NET_TCP_GetPeerData(peer, g_pile->extid);

  /* fails for one that is gone again already: its close comes next, no reason to end the server */
  if(NET_TCP_MakePeerNoDelay(peer) != 0){
    fan::print("a connection was gone before it was set up");
  }
  CloseWhenSilent(peer);
  NET_TCP_StartReadLayer(peer, SockData->ReadLayerID);

  PeerData->state = PeerState_Idle_e;

  PeerData->SessionID = Session::OpenFromTCPPeer(peer);
}

void Close(NET_TCP_peer_t *peer){
  auto PeerData = (TCPMain_PeerData_t *)NET_TCP_GetPeerData(peer, g_pile->extid);

  Session::Close(PeerData->SessionID);

  switch(PeerData->state){
    case PeerState_Idle_e:{
      break;
    }
    case PeerState_Waitting_BasePacket_e:
    case PeerState_Waitting_Data_e:
    {
      A_resize(PeerData->Buffer, 0);
      break;
    }
  }
}

} // namespace TCPPeer
