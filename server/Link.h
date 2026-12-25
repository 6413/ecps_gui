/* Stream links: whoever has the key of one gets into its maker's channel without the password, and watches the maker.
   The link lives in the maker's session and only while that session is in the channel, nothing is saved: the client
   sends it again with its keep alives. Only a keyed hash of the key is kept. */

/* in ScreenShare.h, which comes after this */
void ScreenShare_SetStreamer(Protocol_ChannelID_t ChannelID, Protocol_SessionID_t SessionID, bool Streaming, bool Explicit);

bool Link_Hash(const uint8_t* Key, std::array<uint8_t, 32>& Out){
  return fan::network::crypto::hkdf(
    Key, Protocol::LinkKeySize,
    g_pile->StaticPrivate.data(), g_pile->StaticPrivate.size(),
    "ecps stream link",
    Out.data(), Out.size());
}

/* where the server's web page is, "https://..." without a slash at the end: ECPS_WEB_ADDRESS, empty without one */
const std::string& Link_Address(){
  static const std::string Address = []{
    const char* v = std::getenv("ECPS_WEB_ADDRESS");
    std::string s = v ? v : "";
    while(!s.empty() && s.back() == '/'){
      s.pop_back();
    }
    return s.size() < Protocol::LinkAddressMax ? s : std::string();
  }();
  return Address;
}

void Link_Tell(Protocol_SessionID_t SessionID, Protocol_ChannelID_t ChannelID, bool On, Protocol_SessionID_t Owner){
  Protocol_S2C_t::Channel_Link_t rest;
  __builtin_memset(&rest, 0, sizeof(rest));
  rest.ChannelID = ChannelID;
  rest.On = On;
  rest.Session = Owner;
  const std::string& Address = Link_Address();
  __builtin_memcpy(rest.Address, Address.data(), Address.size());
  Session::WriteCommand(SessionID, 0, Protocol_S2C_t::Channel_Link, rest);
}

/* came into this channel by a link */
bool Link_IsGuest(Protocol_ChannelID_t ChannelID, Protocol_SessionID_t SessionID){
  auto Session = &g_pile->SessionList[SessionID];
  return Session->CameByLink && Session->CameToChannel == ChannelID.i;
}

/* the session whose link this is. Not the one asking: its own link leads nowhere new */
bool Link_Find(const std::array<uint8_t, 32>& Hash, Protocol_SessionID_t Asking, Protocol_SessionID_t* Owner, Protocol_ChannelID_t* ChannelID){
  auto nr = g_pile->SessionList.GetNodeFirst();
  while(nr != g_pile->SessionList.dst){
    auto n = g_pile->SessionList.GetNodeByReference(nr);
    Protocol_SessionID_t SessionID(nr);
    if(n->data.HasLink && n->data.LinkHash == Hash && SessionID != Asking){
      Protocol_ChannelID_t Channel(n->data.LinkChannel);
      if(!IsChannelInvalid(Channel) && Channel_IsInChannel(Channel, SessionID)){
        *Owner = SessionID;
        *ChannelID = Channel;
        return true;
      }
    }
    nr = n->NextNodeReference;
  }
  return false;
}

/* the link is off: those who came by it leave the channel */
void Link_End(Protocol_SessionID_t SessionID){
  auto Session = &g_pile->SessionList[SessionID];
  if(!Session->HasLink){
    return;
  }
  Session->HasLink = false;
  Protocol_ChannelID_t ChannelID(Session->LinkChannel);
  if(IsChannelInvalid(ChannelID)){
    return;
  }
  auto Channel = &g_pile->ChannelList[ChannelID];
  bool Left = false;
  auto nr = Channel->SessionList.GetNodeFirst();
  while(nr != Channel->SessionList.dst){
    auto n = Channel->SessionList.GetNodeByReference(nr);
    auto _nr = n->NextNodeReference;
    Protocol_SessionID_t GuestID = n->data.SessionID;
    auto Guest = &g_pile->SessionList[GuestID];
    if(Link_IsGuest(ChannelID, GuestID) && Guest->CameByHash == Session->LinkHash){
      Guest->CameByLink = false;
      if(Guest->Watching && Guest->WatchChannel == ChannelID.i){
        Guest->Watching = 0;
      }
      ScreenShare_SetStreamer(ChannelID, GuestID, false, false);
      Channel_KickSession(ChannelID, nr);
      Left = true;
    }
    nr = _nr;
  }
  if(Left){
    Channel_BroadcastSessionList(ChannelID);
    Channel_BroadcastChannelList();
  }
}

/* a Channel_Link_Set over udp, from a session that is in the channel. The same one again changes nothing */
void Link_Set(Protocol_SessionID_t SessionID, Protocol_ChannelID_t ChannelID, const uint8_t* Key, bool On){
  if(g_pile->ChannelList[ChannelID].Type != Protocol::ChannelType_ScreenShare_e){
    return;
  }
  /* a link is the way in that its maker gives: one who came by a link has none to give */
  if(Link_IsGuest(ChannelID, SessionID)){
    return;
  }
  auto Session = &g_pile->SessionList[SessionID];
  if(!On){
    Link_End(SessionID);
    Link_Tell(SessionID, ChannelID, false, SessionID);
    return;
  }
  std::array<uint8_t, 32> Hash;
  if(!Link_Hash(Key, Hash)){
    return;
  }
  if(Session->HasLink && Session->LinkChannel == ChannelID.i && Session->LinkHash == Hash){
    return;
  }
  Link_End(SessionID);
  Session->HasLink = true;
  Session->LinkChannel = ChannelID.i;
  Session->LinkHash = Hash;
  Link_Tell(SessionID, ChannelID, true, SessionID);
}
