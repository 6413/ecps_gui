/* Stream links: whoever has the key of one gets into its maker's channel without the password, and watches the maker.
   The maker's client sends it again with its keep alives. The channel keeps it, over restarts too (Channel_Save): it
   works while the maker is away, those who came by it are told when the maker is back. It ends when the maker ends it,
   with the channel, when the channel gets another password, or when the maker was not here with it for LinkKeptDays.
   Only a keyed hash of the key is kept. Everyone who has the link knows the key, so a kept one belongs to the author key
   of its maker (Session_AuthorKey), one link each. Without that key it is only for as long as its maker is here. */
static constexpr uint64_t LinkDay = 24 * 60 * 60;
static constexpr uint64_t LinkKeptDays = 30;
static constexpr std::size_t LinksPerChannel = 32;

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

/* came into this channel by a link. Kept with the channel: a second link into another one doesn't make it a full
   member of the first */
bool Link_IsGuest(Protocol_ChannelID_t ChannelID, Protocol_SessionID_t SessionID, const std::array<uint8_t, 32>* Hash = nullptr){
  auto Channel = &g_pile->ChannelList[ChannelID];
  for(auto nr = Channel->SessionList.GetNodeFirst(); nr != Channel->SessionList.dst;){
    auto n = Channel->SessionList.GetNodeByReference(nr);
    if(n->data.SessionID == SessionID){
      return n->data.ByLink && (!Hash || n->data.ByHash == *Hash);
    }
    nr = n->NextNodeReference;
  }
  return false;
}

Channel_ScreenShare_Data_t* Link_Channel(Protocol_ChannelID_t ChannelID){
  if(IsChannelInvalid(ChannelID) || g_pile->ChannelList[ChannelID].Type != Protocol::ChannelType_ScreenShare_e){
    return nullptr;
  }
  return (Channel_ScreenShare_Data_t *)g_pile->ChannelList[ChannelID].Buffer;
}

/* the channel this link leads to, and the session whose link it is: 0 while that one is away. Not for the one whose
   link it is: its own link leads nowhere new */
bool Link_Find(const std::array<uint8_t, 32>& Hash, Protocol_SessionID_t Asking, Protocol_SessionID_t* Owner, Protocol_ChannelID_t* ChannelID){
  auto Asks = &g_pile->SessionList[Asking];
  if(Asks->HasLink && Asks->LinkHash == Hash){
    return false;
  }
  auto nr = g_pile->SessionList.GetNodeFirst();
  while(nr != g_pile->SessionList.dst){
    auto n = g_pile->SessionList.GetNodeByReference(nr);
    Protocol_SessionID_t SessionID(nr);
    if(n->data.HasLink && n->data.LinkHash == Hash){
      Protocol_ChannelID_t Channel(n->data.LinkChannel);
      if(!IsChannelInvalid(Channel) && Channel_IsInChannel(Channel, SessionID)){
        *Owner = SessionID;
        *ChannelID = Channel;
        return true;
      }
    }
    nr = n->NextNodeReference;
  }
  uint64_t Now = (uint64_t)std::time(nullptr);
  auto cnr = g_pile->ChannelList.GetNodeFirst();
  while(cnr != g_pile->ChannelList.dst){
    auto n = g_pile->ChannelList.GetNodeByReference(cnr);
    if(auto Data = Link_Channel(Protocol_ChannelID_t(cnr))){
      for(const auto& Link : Data->Links){
        if(Link.Hash == Hash && Now < Link.SeenAt + LinkKeptDays * LinkDay){
          *Owner = Protocol_SessionID_t((Protocol_SessionID_t::Type)0);
          *ChannelID = Protocol_ChannelID_t(cnr);
          return true;
        }
      }
    }
    cnr = n->NextNodeReference;
  }
  return false;
}

template <typename F>
void Link_ForEachChannel(F f){
  for(auto nr = g_pile->ChannelList.GetNodeFirst(); nr != g_pile->ChannelList.dst;){
    auto n = g_pile->ChannelList.GetNodeByReference(nr);
    auto _nr = n->NextNodeReference;
    if(auto Data = Link_Channel(Protocol_ChannelID_t(nr))){
      f(Protocol_ChannelID_t(nr), *Data);
    }
    nr = _nr;
  }
}

/* kept for someone else: having the link does not make it theirs */
bool Link_IsOthers(Protocol_SessionID_t SessionID, const std::array<uint8_t, 32>& Hash){
  auto Session = &g_pile->SessionList[SessionID];
  bool Others = false;
  Link_ForEachChannel([&](Protocol_ChannelID_t, Channel_ScreenShare_Data_t& Data){
    for(const auto& Link : Data.Links){
      Others |= Link.Hash == Hash && !(Session->HasAuthorKey && Session->AuthorHash == Link.Author);
    }
  });
  return Others;
}

/* its maker is here with it: kept from now on. The time goes to the disk once a day */
void Link_Keep(Protocol_ChannelID_t ChannelID, Protocol_SessionID_t SessionID, const std::array<uint8_t, 32>& Hash){
  auto Data = Link_Channel(ChannelID);
  auto Session = &g_pile->SessionList[SessionID];
  if(!Data || !Session->HasAuthorKey){
    return;
  }
  uint64_t Now = (uint64_t)std::time(nullptr);
  auto& Links = Data->Links;
  for(auto& Link : Links){
    if(Link.Hash == Hash){
      if(Now >= Link.SeenAt + LinkDay){
        Link.SeenAt = Now;
        Channel_Save();
      }
      return;
    }
  }
  std::erase_if(Links, [&](const auto& Link){ return Now >= Link.SeenAt + LinkKeptDays * LinkDay; });
  if(Links.size() >= LinksPerChannel){
    Links.erase(std::min_element(Links.begin(), Links.end(), [](const auto& a, const auto& b){ return a.SeenAt < b.SeenAt; }));
  }
  Links.push_back({Hash, Session->AuthorHash, Now});
  Channel_Save();
}

/* the channel got another password: the links of those who are not here with theirs end. Before the Channel_Save */
void Link_PasswordChanged(Protocol_ChannelID_t ChannelID){
  auto Data = Link_Channel(ChannelID);
  if(!Data){
    return;
  }
  std::erase_if(Data->Links, [&](const auto& Link){
    for(auto nr = g_pile->SessionList.GetNodeFirst(); nr != g_pile->SessionList.dst;){
      auto n = g_pile->SessionList.GetNodeByReference(nr);
      if(n->data.HasLink && n->data.LinkChannel == ChannelID.i && n->data.LinkHash == Link.Hash &&
        Channel_IsInChannel(ChannelID, Protocol_SessionID_t(nr))){
        return false;
      }
      nr = n->NextNodeReference;
    }
    return true;
  });
}

/* the link is off: those who came by it leave the channel */
void Link_End(Protocol_ChannelID_t ChannelID, const std::array<uint8_t, 32>& Hash){
  auto Data = Link_Channel(ChannelID);
  if(!Data){
    return;
  }
  if(std::erase_if(Data->Links, [&](const auto& Link){ return Link.Hash == Hash; })){
    Channel_Save();
  }
  auto Channel = &g_pile->ChannelList[ChannelID];
  bool Left = false;
  auto nr = Channel->SessionList.GetNodeFirst();
  while(nr != Channel->SessionList.dst){
    auto n = Channel->SessionList.GetNodeByReference(nr);
    auto _nr = n->NextNodeReference;
    Protocol_SessionID_t GuestID = n->data.SessionID;
    auto Guest = &g_pile->SessionList[GuestID];
    if(Link_IsGuest(ChannelID, GuestID, &Hash)){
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
void Link_End(Protocol_SessionID_t SessionID){
  auto Session = &g_pile->SessionList[SessionID];
  if(!Session->HasLink){
    return;
  }
  Session->HasLink = false;
  Link_End(Protocol_ChannelID_t(Session->LinkChannel), Session->LinkHash);
}

/* the kept links of this session's author end, but for this one in this channel */
void Link_EndKept(Protocol_SessionID_t SessionID, Protocol_ChannelID_t But, const std::array<uint8_t, 32>* ButHash){
  auto Session = &g_pile->SessionList[SessionID];
  if(!Session->HasAuthorKey){
    return;
  }
  std::vector<std::pair<Protocol_ChannelID_t, std::array<uint8_t, 32>>> Ended;
  Link_ForEachChannel([&](Protocol_ChannelID_t ChannelID, Channel_ScreenShare_Data_t& Data){
    for(const auto& Link : Data.Links){
      if(Link.Author == Session->AuthorHash && !(ButHash && ChannelID.i == But.i && Link.Hash == *ButHash)){
        Ended.push_back({ChannelID, Link.Hash});
      }
    }
  });
  for(const auto& [ChannelID, Hash] : Ended){
    Link_End(ChannelID, Hash);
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
    /* also one that this session had not said yet */
    Link_EndKept(SessionID, ChannelID, nullptr);
    Link_Tell(SessionID, ChannelID, false, SessionID);
    return;
  }
  std::array<uint8_t, 32> Hash;
  if(!Link_Hash(Key, Hash) || Link_IsOthers(SessionID, Hash)){
    return;
  }
  if(Session->HasLink && Session->LinkChannel == ChannelID.i && Session->LinkHash == Hash){
    Link_Keep(ChannelID, SessionID, Hash);
    return;
  }
  Link_End(SessionID);
  Link_EndKept(SessionID, ChannelID, &Hash);
  Session->HasLink = true;
  Session->LinkChannel = ChannelID.i;
  Session->LinkHash = Hash;
  Link_Keep(ChannelID, SessionID, Hash);
  Link_Tell(SessionID, ChannelID, true, SessionID);
  /* those who came while it was away watch this session from now on */
  auto Channel = &g_pile->ChannelList[ChannelID];
  for(auto nr = Channel->SessionList.GetNodeFirst(); nr != Channel->SessionList.dst;){
    auto n = Channel->SessionList.GetNodeByReference(nr);
    Protocol_SessionID_t GuestID = n->data.SessionID;
    if(Link_IsGuest(ChannelID, GuestID, &Hash)){
      Link_Tell(GuestID, ChannelID, true, SessionID);
    }
    nr = n->NextNodeReference;
  }
}
