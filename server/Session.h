/* defined in ScreenShare.h, which comes after this */
void ScreenShare_SetStreamer(Protocol_ChannelID_t ChannelID, Protocol_SessionID_t SessionID, bool Streaming, bool Explicit);
/* in Profile.h */
void Profile_SessionClosed(Protocol_SessionID_t SessionID);

namespace Session{

bool IsInvalid(Protocol_SessionID_t SessionID){
  if(g_pile->SessionList.inri(SessionID)){
    return true;
  }
  if(g_pile->SessionList.IsNRSentinel(SessionID)){
    return true;
  }
  if(g_pile->SessionList.IsNodeReferenceRecycled(SessionID)){
    return true;
  }

  return false;
}

/* to a session that is gone (a channel without its host, a closed one) nothing is sent */
void WriteCommand(Protocol_SessionID_t SessionID, uint32_t ID, Protocol_CI_t Command, auto&&...args){
  if(IsInvalid(SessionID)){
    return;
  }
  auto Session = &g_pile->SessionList[SessionID];
  if(Session->TCP.peer == nullptr){
    return;
  }
  TCP_WriteCommand(Session->TCP.peer, ID, Command, args...);
}

Protocol_SessionID_t OpenFromTCPPeer(NET_TCP_peer_t *peer){
  auto SessionID = g_pile->SessionList.NewNodeLast();
  auto Session = &g_pile->SessionList[SessionID];

  Session->AccountID = Protocol_AccountID_t::GetInvalid();
  Session->HasAuthorKey = false;
  Session->HeardAt = EV_nowi(&g_pile->listener);
  Session->HasLink = false;
  Session->CameByLink = false;
  Session->ChatWindowAt = 0;
  Session->ChatSent = 0;

  Session->ChannelList.Open();

  Session->TCP.peer = peer;
  new (&Session->TCP.Crypto) fan::network::crypto::secure_stream_t();

  Session->UsernameChangedAt = 0;
  Session->Watching = 0;
  Username_AssignDefault(SessionID, peer->sdstaddr.ip);

  g_voice_stats.of(SessionID) = {}; /* a number is used again after its session is gone */
  Session->UDP.Address.ip = 0;
  Session->UDP.Crypto = {};
  Session->UDP.RecoveryWindowAt = 0;
  Session->UDP.RecoverySent = 0;

  return SessionID;
}

void _Close_ChannelClose(Protocol_ChannelID_t ChannelID){
  auto Channel = &g_pile->ChannelList[ChannelID];
  auto nr = Channel->SessionList.GetNodeFirst();
  while(nr != Channel->SessionList.dst){
    auto n = Channel->SessionList.GetNodeByReference(nr);
    auto _nr = n->NextNodeReference;
    Channel_KickSession(
      ChannelID,
      nr,
      Protocol::KickedFromChannel_Reason_t::ChannelIsClosed);
    nr = _nr;
  }
}

void Close(Protocol_SessionID_t SessionID){
  auto Session = &g_pile->SessionList[SessionID];
  Session->TCP.peer = nullptr;

  auto nr = Session->ChannelList.GetNodeFirst();
  while(nr != Session->ChannelList.dst){
    auto n = Session->ChannelList.GetNodeByReference(nr);
    Protocol_ChannelID_t ChannelID = n->data.ChannelID;
    auto Channel = &g_pile->ChannelList[ChannelID];
    Channel->SessionList.unlrec(n->data.ChannelSessionID);
    switch(Channel->Type){
      case Protocol::ChannelType_ScreenShare_e:{
        auto ChannelData = (Channel_ScreenShare_Data_t *)Channel->Buffer;
        /* the host closing keeps the channel, the same as leaving it */
        if(ChannelData->HostSessionID == SessionID){
          Channel_DropHost(ChannelID);
        }
        ScreenShare_SetStreamer(ChannelID, SessionID, false, false);
        Channel_BroadcastSessionList(ChannelID);
        break;
      }
    }
    nr = n->NextNodeReference;
  }
  Session->ChannelList.Close();
  Profile_SessionClosed(SessionID);

  // free the node so ids get reused; recycled ids are rejected by Session::IsInvalid
  g_pile->SessionList.unlrec(SessionID);

  Channel_BroadcastChannelList();
}

} // namespace Session
