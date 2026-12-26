bool IsChannelInvalid(Protocol_ChannelID_t ID){
  if(g_pile->ChannelList.inri(ID)){
    return true;
  }
  if(g_pile->ChannelList.IsNRSentinel(ID)){
    return true;
  }
  if(g_pile->ChannelList.IsNodeReferenceRecycled(ID)){
    return true;
  }
  return false;
}
bool IsChannelSessionInvalid(Protocol_ChannelID_t ChannelID, Protocol_ChannelSessionID_t ChannelSessionID){
  auto Channel = &g_pile->ChannelList[ChannelID];

  if(Channel->SessionList.inri(ChannelSessionID)){
    return true;
  }
  if(Channel->SessionList.IsNRSentinel(ChannelSessionID)){
    return true;
  }
  if(Channel->SessionList.IsNodeReferenceRecycled(ChannelSessionID)){
    return true;
  }
  return false;
}
bool
IsAnythingInvalid(
  Protocol_SessionID_t SessionID,
  Protocol_ChannelID_t ChannelID,
  Protocol_ChannelSessionID_t ChannelSessionID
){
  if(IsChannelInvalid(ChannelID) == true){
    return true;
  }
  if(IsChannelSessionInvalid(ChannelID, ChannelSessionID) == true){
    return true;
  }
  auto Channel = &g_pile->ChannelList[ChannelID];
  auto ChannelSession = &Channel->SessionList[ChannelSessionID];
  if(ChannelSession->SessionID != SessionID){
    return true;
  }
  return false;
}

/* HKDF with the server's private key as the salt: a stolen hash can't be tried against guesses without the key */
bool Channel_HashPassword(const char* Password, std::array<uint8_t, 32>& Out){
  return fan::network::crypto::hkdf(
    (const uint8_t*)Password, std::strlen(Password),
    g_pile->StaticPrivate.data(), g_pile->StaticPrivate.size(),
    "ecps channel password",
    Out.data(), Out.size());
}
bool Channel_HasPassword(Protocol_ChannelID_t ChannelID){
  auto Channel = &g_pile->ChannelList[ChannelID];
  if(Channel->Type != Protocol::ChannelType_ScreenShare_e){
    return false;
  }
  return ((Channel_ScreenShare_Data_t *)Channel->Buffer)->HasPassword;
}
/* true when the channel has no password or this is it. Takes the same time whatever the password is */
bool Channel_CheckPassword(Protocol_ChannelID_t ChannelID, const char* Password){
  if(!Channel_HasPassword(ChannelID)){
    return true;
  }
  auto ChannelData = (Channel_ScreenShare_Data_t *)g_pile->ChannelList[ChannelID].Buffer;
  std::array<uint8_t, 32> Given;
  if(!Channel_HashPassword(Password, Given)){
    return false;
  }
  uint8_t Difference = 0;
  for(size_t i = 0; i < Given.size(); i++){
    Difference |= Given[i] ^ ChannelData->PasswordHash[i];
  }
  return Difference == 0;
}

#include <cstdio>
#include <cstdint>

const char* GetSessionUsername(Protocol_SessionID_t SessionID);
bool Username_Equal(const char* a, const char* b);

void Channel_Save();

ChannelList_NodeReference_t AddChannel_ScreenShare(Protocol_SessionID_t HostSessionID){
  auto cnr = g_pile->ChannelList.NewNodeLast();
  auto cn = g_pile->ChannelList.GetNodeByReference(cnr);

  cn->data.Type = Protocol::ChannelType_ScreenShare_e;
  cn->data.SessionList.Open();
  cn->data.Buffer = A_resize(0, sizeof(Channel_ScreenShare_Data_t));
  auto data = new (cn->data.Buffer) Channel_ScreenShare_Data_t;
  data->HostSessionID = HostSessionID;
  snprintf(data->OwnerName, sizeof(data->OwnerName), "%s", g_pile->SessionList[HostSessionID].Username);

  Channel_Save();
  return cnr;
}

/* the host left or closed: the channel stays, without a host, for the owner to come back to */
void Channel_DropHost(Protocol_ChannelID_t ChannelID){
  auto ChannelData = (Channel_ScreenShare_Data_t *)g_pile->ChannelList[ChannelID].Buffer;
  ChannelData->HostSessionID = (Protocol_SessionID_t::Type)-1;
  /* control of the host's mouse, keyboard and MIDI was the host's to give: it ends with the host leaving */
  ChannelData->Flag = 0;
}

/* the owner joining a channel without a host is its host again */
void Channel_ReclaimHost(Protocol_ChannelID_t ChannelID, Protocol_SessionID_t SessionID){
  auto Channel = &g_pile->ChannelList[ChannelID];
  if(Channel->Type != Protocol::ChannelType_ScreenShare_e){
    return;
  }
  auto ChannelData = (Channel_ScreenShare_Data_t *)Channel->Buffer;
  const char *Name = g_pile->SessionList[SessionID].Username;
  if(GetSessionUsername(ChannelData->HostSessionID)[0] == 0 && Name[0] && Username_Equal(Name, ChannelData->OwnerName)){
    ChannelData->HostSessionID = SessionID;
  }
}

/* the name a channel shows: its host's, which follows renames, or the owner's while the host is away */
const char* Channel_ShownName(Protocol_ChannelID_t ChannelID){
  auto Channel = &g_pile->ChannelList[ChannelID];
  if(Channel->Type != Protocol::ChannelType_ScreenShare_e){
    return "";
  }
  auto ChannelData = (Channel_ScreenShare_Data_t *)Channel->Buffer;
  if(ChannelData->Title[0]){
    return ChannelData->Title;
  }
  const char *HostName = GetSessionUsername(ChannelData->HostSessionID);
  if(HostName[0]){
    snprintf(ChannelData->OwnerName, sizeof(ChannelData->OwnerName), "%s", HostName);
  }
  return ChannelData->OwnerName;
}

/* an owner's channel waiting without a host and without a password, for "Add new" to give back instead of a second one */
bool Channel_FindOwnedEmpty(Protocol_SessionID_t SessionID, Protocol_ChannelID_t *Out){
  const char *Name = g_pile->SessionList[SessionID].Username;
  if(!Name[0]){
    return false;
  }
  auto nr = g_pile->ChannelList.GetNodeFirst();
  while(nr != g_pile->ChannelList.dst){
    auto n = g_pile->ChannelList.GetNodeByReference(nr);
    Protocol_ChannelID_t ChannelID(nr);
    if(n->data.Type == Protocol::ChannelType_ScreenShare_e){
      auto ChannelData = (Channel_ScreenShare_Data_t *)n->data.Buffer;
      if(GetSessionUsername(ChannelData->HostSessionID)[0] == 0 && !ChannelData->HasPassword &&
        Username_Equal(Name, ChannelData->OwnerName)){
        *Out = ChannelID;
        return true;
      }
    }
    nr = n->NextNodeReference;
  }
  return false;
}

void
Channel_KickSession(
  Protocol_ChannelID_t ChannelID,
  Protocol_ChannelSessionID_t ChannelSessionID,
  Protocol::KickedFromChannel_Reason_t Reason = Protocol::KickedFromChannel_Reason_t::Unknown
){
  auto Channel = &g_pile->ChannelList[ChannelID];
  auto ChannelSession = &Channel->SessionList[ChannelSessionID];
  auto Session = &g_pile->SessionList[ChannelSession->SessionID];

  Protocol_S2C_t::KickedFromChannel_t rest;
  rest.ChannelID = ChannelID;
  rest.Reason = Reason;
  TCP_WriteCommand(
    Session->TCP.peer,
    0,
    Protocol_S2C_t::KickedFromChannel,
    rest);

  Session->ChannelList.unlrec(ChannelSession->SessionChannelID);
  Channel->SessionList.unlrec(ChannelSessionID);
}

void Channel_BroadcastChannelList();

/* the host deletes its channel: everyone in it is sent out, told it was closed, and the channel is gone, with its
   chat and password. Its id can be handed out again, ids held by the clients are rejected as recycled */
void Channel_Delete(Protocol_ChannelID_t ChannelID){
  auto Channel = &g_pile->ChannelList[ChannelID];
  auto nr = Channel->SessionList.GetNodeFirst();
  while(nr != Channel->SessionList.dst){
    auto n = Channel->SessionList.GetNodeByReference(nr);
    auto _nr = n->NextNodeReference;
    auto Session = &g_pile->SessionList[n->data.SessionID];
    if(Session->Watching && Session->WatchChannel == ChannelID.i){
      Session->Watching = 0;
    }
    Channel_KickSession(ChannelID, nr, Protocol::KickedFromChannel_Reason_t::ChannelIsClosed);
    nr = _nr;
  }
  if(Channel->Type == Protocol::ChannelType_ScreenShare_e){
    ((Channel_ScreenShare_Data_t *)Channel->Buffer)->~Channel_ScreenShare_Data_t();
  }
  A_resize(Channel->Buffer, 0);
  Channel->Buffer = nullptr;
  Channel->SessionList.Close();
  g_pile->ChannelList.unlrec(ChannelID);
  Channel_Save();
  Channel_BroadcastChannelList();
}

/* ---- channels across restarts ------------------------------------------------------------------------------ */
/* The server keeps a channel when its host leaves, but a restart would lose them all. Only what makes a channel
   is kept: its owner, title, password hash and chat (the history and the pinned messages). Sessions and streams
   belong to the run. The hash is keyed with ecps_server.key, which stays next to this file, so the passwords still
   open their channels after an update. A file from before the chat (CH01) still loads, without chat */
static constexpr const char* ChannelStateFile = "channels.dat";
// 03: who wrote each message (the hash of its author key) after the pins. 02 has the chat without it, 01 no chat
static constexpr char ChannelStateMagic[8] = {'E', 'C', 'P', 'S', 'C', 'H', '0', '3'};
static constexpr char ChannelStateMagicV2[8] = {'E', 'C', 'P', 'S', 'C', 'H', '0', '2'};
static constexpr char ChannelStateMagicV1[8] = {'E', 'C', 'P', 'S', 'C', 'H', '0', '1'};

/* The stream links (Link.h) come after all the channels, each with the number of its channel in the file: a server from
   before them reads the channels and stops there */
static constexpr char ChannelLinksMagic[8] = {'E', 'C', 'P', 'S', 'L', 'K', '0', '1'};

/* a chat message without its channel and session: those belong to the run */
static bool Channel_WriteChatMessage(std::FILE* file, const Protocol_S2C_t::Channel_Chat_Message_t& message) {
  uint16_t length = std::min<uint16_t>(message.Length, (uint16_t)sizeof(message.Text));
  return std::fwrite(message.Name, 1, sizeof(message.Name), file) == sizeof(message.Name) &&
    std::fwrite(&message.Id, sizeof(message.Id), 1, file) == 1 &&
    std::fwrite(&message.Time, sizeof(message.Time), 1, file) == 1 &&
    std::fwrite(&length, sizeof(length), 1, file) == 1 &&
    std::fwrite(message.Text, 1, length, file) == length;
}

static bool Channel_ReadChatMessage(std::FILE* file, Protocol_S2C_t::Channel_Chat_Message_t& message, Protocol_ChannelID_t channel) {
  std::memset(&message, 0, sizeof(message));
  message.ChannelID = channel;
  message.From = Protocol_SessionID_t((Protocol_SessionID_t::Type)-1);
  uint16_t length = 0;
  if (std::fread(message.Name, 1, sizeof(message.Name), file) != sizeof(message.Name) ||
    std::fread(&message.Id, sizeof(message.Id), 1, file) != 1 ||
    std::fread(&message.Time, sizeof(message.Time), 1, file) != 1 ||
    std::fread(&length, sizeof(length), 1, file) != 1 || length > sizeof(message.Text) ||
    std::fread(message.Text, 1, length, file) != length) {
    return false;
  }
  message.Name[sizeof(message.Name) - 1] = 0;
  message.Length = length;
  return true;
}

void Channel_Save() {
  std::string temporary = std::string(ChannelStateFile) + ".tmp";
  std::FILE* file = std::fopen(temporary.c_str(), "wb");
  if (!file) {
    fan::print("channels: can't write", ChannelStateFile);
    return;
  }
  uint32_t count = 0;
  auto nr = g_pile->ChannelList.GetNodeFirst();
  while (nr != g_pile->ChannelList.dst) {
    auto node = g_pile->ChannelList.GetNodeByReference(nr);
    if (node->data.Type == Protocol::ChannelType_ScreenShare_e) {
      ++count;
    }
    nr = node->NextNodeReference;
  }
  bool ok = std::fwrite(ChannelStateMagic, 1, sizeof(ChannelStateMagic), file) == sizeof(ChannelStateMagic) &&
    std::fwrite(&count, sizeof(count), 1, file) == 1;
  nr = g_pile->ChannelList.GetNodeFirst();
  while (ok && nr != g_pile->ChannelList.dst) {
    auto node = g_pile->ChannelList.GetNodeByReference(nr);
    if (node->data.Type == Protocol::ChannelType_ScreenShare_e) {
      auto data = (Channel_ScreenShare_Data_t*)node->data.Buffer;
      uint8_t has_password = data->HasPassword ? 1 : 0;
      ok = std::fwrite(data->OwnerName, 1, sizeof(data->OwnerName), file) == sizeof(data->OwnerName) &&
        std::fwrite(data->Title, 1, sizeof(data->Title), file) == sizeof(data->Title) &&
        std::fwrite(&has_password, 1, sizeof(has_password), file) == sizeof(has_password) &&
        std::fwrite(data->PasswordHash.data(), 1, data->PasswordHash.size(), file) == data->PasswordHash.size();
      uint32_t history = (uint32_t)data->ChatHistory.size();
      uint32_t pinned = (uint32_t)data->ChatPinned.size();
      ok = ok && std::fwrite(&data->ChatNextId, sizeof(data->ChatNextId), 1, file) == 1 &&
        std::fwrite(&history, sizeof(history), 1, file) == 1;
      for (const auto& message : data->ChatHistory) {
        ok = ok && Channel_WriteChatMessage(file, message);
      }
      ok = ok && std::fwrite(&pinned, sizeof(pinned), 1, file) == 1;
      for (const auto& pin : data->ChatPinned) {
        uint8_t has_original = pin.HasOriginal ? 1 : 0;
        ok = ok && std::fwrite(&pin.Id, sizeof(pin.Id), 1, file) == 1 &&
          std::fwrite(&has_original, 1, 1, file) == 1 &&
          (!pin.HasOriginal || Channel_WriteChatMessage(file, pin.Original)) &&
          Channel_WriteChatMessage(file, pin.Pin);
      }
      uint32_t authors = (uint32_t)data->ChatAuthors.size();
      ok = ok && std::fwrite(&authors, sizeof(authors), 1, file) == 1;
      for (const auto& [id, hash] : data->ChatAuthors) {
        ok = ok && std::fwrite(&id, sizeof(id), 1, file) == 1 && std::fwrite(hash.data(), 1, hash.size(), file) == hash.size();
      }
    }
    nr = node->NextNodeReference;
  }
  std::vector<std::pair<uint32_t, Channel_ScreenShare_Data_t::Link_t>> links;
  uint32_t index = 0;
  for (nr = g_pile->ChannelList.GetNodeFirst(); nr != g_pile->ChannelList.dst;) {
    auto node = g_pile->ChannelList.GetNodeByReference(nr);
    if (node->data.Type == Protocol::ChannelType_ScreenShare_e) {
      for (const auto& link : ((Channel_ScreenShare_Data_t*)node->data.Buffer)->Links) {
        links.push_back({index, link});
      }
      ++index;
    }
    nr = node->NextNodeReference;
  }
  uint32_t link_count = (uint32_t)links.size();
  ok = ok && std::fwrite(ChannelLinksMagic, 1, sizeof(ChannelLinksMagic), file) == sizeof(ChannelLinksMagic) &&
    std::fwrite(&link_count, sizeof(link_count), 1, file) == 1;
  for (const auto& [channel, link] : links) {
    ok = ok && std::fwrite(&channel, sizeof(channel), 1, file) == 1 &&
      std::fwrite(link.Hash.data(), 1, link.Hash.size(), file) == link.Hash.size() &&
      std::fwrite(link.Author.data(), 1, link.Author.size(), file) == link.Author.size() &&
      std::fwrite(&link.SeenAt, sizeof(link.SeenAt), 1, file) == 1;
  }
  std::fflush(file);
  bool closed = std::fclose(file) == 0;
  if (ok && closed) {
    std::remove(ChannelStateFile);
    if (std::rename(temporary.c_str(), ChannelStateFile) != 0) {
      fan::print("channels: can't replace", ChannelStateFile);
      std::remove(temporary.c_str());
    }
  }
  else {
    std::remove(temporary.c_str());
    fan::print("channels: save failed");
  }
}

void Channel_Load() {
  std::FILE* file = std::fopen(ChannelStateFile, "rb");
  if (!file) {
    return;
  }
  char magic[sizeof(ChannelStateMagic)] = {};
  uint32_t count = 0;
  bool read_magic = std::fread(magic, 1, sizeof(magic), file) == sizeof(magic);
  bool has_authors = read_magic && std::memcmp(magic, ChannelStateMagic, sizeof(magic)) == 0;
  bool has_chat = has_authors || (read_magic && std::memcmp(magic, ChannelStateMagicV2, sizeof(magic)) == 0);
  if (!read_magic || (!has_chat && std::memcmp(magic, ChannelStateMagicV1, sizeof(magic)) != 0) ||
    std::fread(&count, sizeof(count), 1, file) != 1 || count > 4096) {
    std::fclose(file);
    fan::print("channels:", ChannelStateFile, "is not a channel file");
    return;
  }
  uint32_t loaded = 0;
  std::unordered_map<uint32_t, Channel_ScreenShare_Data_t*> by_index;
  uint32_t i = 0;
  for (; i < count; ++i) {
    char owner[32] = {};
    char title[32] = {};
    uint8_t has_password = 0;
    uint8_t password_hash[32] = {};
    if (std::fread(owner, 1, sizeof(owner), file) != sizeof(owner) ||
      std::fread(title, 1, sizeof(title), file) != sizeof(title) ||
      std::fread(&has_password, 1, sizeof(has_password), file) != sizeof(has_password) ||
      std::fread(password_hash, 1, sizeof(password_hash), file) != sizeof(password_hash)) {
      break;
    }
    owner[sizeof(owner) - 1] = 0;
    title[sizeof(title) - 1] = 0;
    // the chat comes after: read it whole before the channel is made, a cut file keeps what came before
    uint32_t next_id = 1;
    std::deque<Protocol_S2C_t::Channel_Chat_Message_t> history;
    std::vector<Channel_ScreenShare_Data_t::ChatPinned_t> pins;
    std::unordered_map<uint32_t, std::array<uint8_t, 32>> authors;
    if (has_chat) {
      Protocol_ChannelID_t no_channel;
      uint32_t history_count = 0;
      bool chat_ok = std::fread(&next_id, sizeof(next_id), 1, file) == 1 &&
        std::fread(&history_count, sizeof(history_count), 1, file) == 1 && history_count <= 4096;
      for (uint32_t m = 0; chat_ok && m < history_count; ++m) {
        history.emplace_back();
        chat_ok = Channel_ReadChatMessage(file, history.back(), no_channel);
      }
      uint32_t pin_count = 0;
      chat_ok = chat_ok && std::fread(&pin_count, sizeof(pin_count), 1, file) == 1 && pin_count <= 4096;
      for (uint32_t m = 0; chat_ok && m < pin_count; ++m) {
        Channel_ScreenShare_Data_t::ChatPinned_t pin;
        uint8_t has_original = 0;
        chat_ok = std::fread(&pin.Id, sizeof(pin.Id), 1, file) == 1 && std::fread(&has_original, 1, 1, file) == 1 &&
          (!has_original || Channel_ReadChatMessage(file, pin.Original, no_channel)) &&
          Channel_ReadChatMessage(file, pin.Pin, no_channel);
        pin.HasOriginal = has_original != 0;
        pins.push_back(pin);
      }
      uint32_t author_count = 0;
      if (has_authors) {
        chat_ok = chat_ok && std::fread(&author_count, sizeof(author_count), 1, file) == 1 && author_count <= 8192;
      }
      for (uint32_t m = 0; chat_ok && m < author_count; ++m) {
        uint32_t id = 0;
        std::array<uint8_t, 32> hash{};
        chat_ok = std::fread(&id, sizeof(id), 1, file) == 1 && std::fread(hash.data(), 1, hash.size(), file) == hash.size();
        authors[id] = hash;
      }
      if (!chat_ok) {
        break;
      }
    }
    if (!owner[0]) {
      continue;
    }
    auto cnr = g_pile->ChannelList.NewNodeLast();
    auto cn = g_pile->ChannelList.GetNodeByReference(cnr);
    cn->data.Type = Protocol::ChannelType_ScreenShare_e;
    cn->data.SessionList.Open();
    cn->data.Buffer = A_resize(0, sizeof(Channel_ScreenShare_Data_t));
    auto data = new (cn->data.Buffer) Channel_ScreenShare_Data_t;
    data->HostSessionID = (Protocol_SessionID_t::Type)-1;
    snprintf(data->OwnerName, sizeof(data->OwnerName), "%s", owner);
    snprintf(data->Title, sizeof(data->Title), "%s", title);
    data->HasPassword = has_password != 0;
    std::memcpy(data->PasswordHash.data(), password_hash, sizeof(password_hash));
    // the messages carry the channel's id of this run
    for (auto& message : history) {
      message.ChannelID = cnr;
    }
    for (auto& pin : pins) {
      pin.Original.ChannelID = cnr;
      pin.Pin.ChannelID = cnr;
    }
    data->ChatHistory = std::move(history);
    data->ChatPinned = std::move(pins);
    data->ChatAuthors = std::move(authors);
    data->ChatNextId = std::max<uint32_t>(next_id, 1);
    by_index[i] = data;
    ++loaded;
  }
  char links_magic[sizeof(ChannelLinksMagic)] = {};
  uint32_t link_count = 0;
  if (i == count && std::fread(links_magic, 1, sizeof(links_magic), file) == sizeof(links_magic) &&
    std::memcmp(links_magic, ChannelLinksMagic, sizeof(links_magic)) == 0 &&
    std::fread(&link_count, sizeof(link_count), 1, file) == 1 && link_count <= 65536) {
    for (uint32_t l = 0; l < link_count; ++l) {
      uint32_t channel = 0;
      Channel_ScreenShare_Data_t::Link_t link;
      if (std::fread(&channel, sizeof(channel), 1, file) != 1 ||
        std::fread(link.Hash.data(), 1, link.Hash.size(), file) != link.Hash.size() ||
        std::fread(link.Author.data(), 1, link.Author.size(), file) != link.Author.size() ||
        std::fread(&link.SeenAt, sizeof(link.SeenAt), 1, file) != 1) {
        break;
      }
      if (auto found = by_index.find(channel); found != by_index.end()) {
        found->second->Links.push_back(link);
      }
    }
  }
  std::fclose(file);
  fan::print("channels: loaded", loaded, "from", ChannelStateFile);
}

uint32_t GetChannelUserCount(Protocol_ChannelID_t ChannelID) {
  if (IsChannelInvalid(ChannelID)) return 0;
  
  auto& Channel = g_pile->ChannelList[ChannelID];
  uint32_t count = 0;
  
  auto nr = Channel.SessionList.GetNodeFirst();
  while (nr != Channel.SessionList.dst) {
    auto n = Channel.SessionList.GetNodeByReference(nr);
    count++;
    nr = n->NextNodeReference;
  }
  
  return count;
}

const char* GetChannelName(Protocol_ChannelID_t ChannelID) {
  static char name_buffer[64];
  if (IsChannelInvalid(ChannelID)) return "Invalid";
  
  auto& Channel = g_pile->ChannelList[ChannelID];
  switch(Channel.Type) {
    case Protocol::ChannelType_ScreenShare_e:
      snprintf(name_buffer, sizeof(name_buffer), "Screen Share");
      break;
    default:
      snprintf(name_buffer, sizeof(name_buffer), "Channel #%u", (unsigned)ChannelID.i);
      break;
  }
  return name_buffer;
}

Protocol_SessionID_t GetChannelHost(Protocol_ChannelID_t ChannelID) {
  if (IsChannelInvalid(ChannelID)) {
    Protocol_SessionID_t invalid;
    invalid = (Protocol_SessionID_t::Type)-1;
    return invalid;
  }
  
  auto& Channel = g_pile->ChannelList[ChannelID];
  switch(Channel.Type) {
    case Protocol::ChannelType_ScreenShare_e: {
      auto ChannelData = (Channel_ScreenShare_Data_t*)Channel.Buffer;
      return ChannelData->HostSessionID;
    }
    default: {
      Protocol_SessionID_t invalid;
      invalid = (Protocol_SessionID_t::Type)-1;
      return invalid;
    }
  }
}

// A session's name: the one it picked, or User_ and six hex digits made from its IP address. The digits are an
// HKDF of the address with the server's private key as the salt: the same address gets the same name on this
// server every time, and the name can't be turned back into the address (without the key there is nothing to try)
const char* GetSessionUsername(Protocol_SessionID_t SessionID) {
  /* a channel can have no host session, and ids of closed sessions are recycled */
  if (g_pile->SessionList.inri(SessionID) ||
    g_pile->SessionList.IsNRSentinel(SessionID) ||
    g_pile->SessionList.IsNodeReferenceRecycled(SessionID)) {
    return "";
  }
  return g_pile->SessionList[SessionID].Username;
}

bool Username_Equal(const char* a, const char* b) {
  for (;; ++a, ++b) {
    char x = *a, y = *b;
    if (x >= 'A' && x <= 'Z') x += 'a' - 'A';
    if (y >= 'A' && y <= 'Z') y += 'a' - 'A';
    if (x != y) return false;
    if (!x) return true;
  }
}

/* names are compared without case, and the default names of other sessions count */
bool Username_IsTaken(const char* Name, Protocol_SessionID_t Except, Protocol_SessionID_t* Holder = nullptr) {
  auto nr = g_pile->SessionList.GetNodeFirst();
  while (nr != g_pile->SessionList.dst) {
    auto n = g_pile->SessionList.GetNodeByReference(nr);
    Protocol_SessionID_t Other(nr);
    if (Other != Except && n->data.Username[0] && Username_Equal(n->data.Username, Name)) {
      if (Holder) {
        *Holder = Other;
      }
      return true;
    }
    nr = n->NextNodeReference;
  }
  return false;
}

/* 1 to 24 of letters, digits, space, _ . -, no space at either end. The client checks the same */
bool Username_IsValid(const char* Name) {
  size_t length = strlen(Name);
  if (length < 1 || length > 24 || Name[0] == ' ' || Name[length - 1] == ' ') {
    return false;
  }
  for (size_t i = 0; i < length; ++i) {
    char c = Name[i];
    bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '_' || c == '.' || c == '-';
    if (!ok) {
      return false;
    }
  }
  return true;
}

void Username_AssignDefault(Protocol_SessionID_t SessionID, uint32_t Ip) {
  auto Session = &g_pile->SessionList[SessionID];
  Session->Username[0] = 0;

  uint8_t IpBytes[4];
  __builtin_memcpy(IpBytes, &Ip, sizeof(IpBytes));
  uint8_t Derived[3];
  char Base[16];
  if (fan::network::crypto::hkdf(
    IpBytes, sizeof(IpBytes),
    g_pile->StaticPrivate.data(), g_pile->StaticPrivate.size(),
    "ecps default username v1", Derived, sizeof(Derived))) {
    snprintf(Base, sizeof(Base), "User_%02x%02x%02x", Derived[0], Derived[1], Derived[2]);
  }
  else {
    snprintf(Base, sizeof(Base), "User_%u", (unsigned)(unsigned short)SessionID);
  }

  /* two clients behind one address would get the same digits */
  char Name[32];
  snprintf(Name, sizeof(Name), "%s", Base);
  for (int Copy = 2; Username_IsTaken(Name, SessionID) && Copy < 1000; ++Copy) {
    snprintf(Name, sizeof(Name), "%s_%d", Base, Copy);
  }
  snprintf(Session->Username, sizeof(Session->Username), "%s", Name);
}

/* who is in a channel with a password is told only to those in it: to the others the list is empty */
bool Channel_IsInChannel(Protocol_ChannelID_t ChannelID, Protocol_SessionID_t SessionID) {
  auto& Channel = g_pile->ChannelList[ChannelID];
  auto nr = Channel.SessionList.GetNodeFirst();
  while (nr != Channel.SessionList.dst) {
    auto n = Channel.SessionList.GetNodeByReference(nr);
    if (n->data.SessionID == SessionID) {
      return true;
    }
    nr = n->NextNodeReference;
  }
  return false;
}

void Channel_SendSessionList(NET_TCP_peer_t *peer, uint32_t ID, Protocol_ChannelID_t ChannelID, Protocol_SessionID_t Viewer) {
  auto& Channel = g_pile->ChannelList[ChannelID];
  Protocol_SessionID_t host_session = GetChannelHost(ChannelID);
  bool hidden = Channel_HasPassword(ChannelID) && !Channel_IsInChannel(ChannelID, Viewer);

  std::vector<Protocol_S2C_t::SessionInfo_t> infos;
  auto nr = hidden ? Channel.SessionList.dst : Channel.SessionList.GetNodeFirst();
  while (nr != Channel.SessionList.dst) {
    auto n = Channel.SessionList.GetNodeByReference(nr);

    Protocol_S2C_t::SessionInfo_t info{};
    info.SessionID = n->data.SessionID;
    info.ChannelSessionID = Protocol_ChannelSessionID_t(nr);
    info.AccountID = g_pile->SessionList[n->data.SessionID].AccountID;
    info.IsHost = (n->data.SessionID == host_session) ? 1 : 0;
    info.JoinedAt = 0;
    strncpy((char*)info.Username, GetSessionUsername(n->data.SessionID), sizeof(info.Username) - 1);
    info.Username[sizeof(info.Username) - 1] = '\0';
    infos.push_back(info);

    nr = n->NextNodeReference;
  }

  Protocol_S2C_t::ChannelSessionList_t session_list;
  session_list.ChannelID = ChannelID;
  session_list.SessionCount = (uint16_t)infos.size();
  TCP_WriteCommand(peer, ID, Protocol_S2C_t::ChannelSessionList, session_list);
  if (!infos.empty()) {
    TCP_write_DynamicPointer(peer, infos.data(), infos.size() * sizeof(Protocol_S2C_t::SessionInfo_t));
  }
}

// one who came by a stream link is told only of the channel the link leads to
void Channel_SendChannelList(NET_TCP_peer_t *peer, uint32_t ID, Protocol_SessionID_t Viewer) {
  auto &viewer = g_pile->SessionList[Viewer];
  std::vector<Protocol_S2C_t::ChannelInfo_t> infos;
  auto nr = g_pile->ChannelList.GetNodeFirst();
  while (nr != g_pile->ChannelList.dst) {
    auto n = g_pile->ChannelList.GetNodeByReference(nr);
    Protocol_ChannelID_t channel_id(nr);
    if (viewer.CameByLink && viewer.CameToChannel != channel_id.i) {
      nr = n->NextNodeReference;
      continue;
    }

    Protocol_S2C_t::ChannelInfo_t info{};
    info.ChannelID = channel_id;
    info.Type = n->data.Type;
    info.UserCount = GetChannelUserCount(channel_id);
    info.HostSessionID = GetChannelHost(channel_id);
    info.IsPasswordProtected = Channel_HasPassword(channel_id) ? 1 : 0;
    strncpy(info.Name, Channel_ShownName(channel_id), sizeof(info.Name) - 1);
    info.Name[sizeof(info.Name) - 1] = '\0';
    infos.push_back(info);

    nr = n->NextNodeReference;
  }

  Protocol_S2C_t::ChannelList_t channel_list;
  channel_list.ChannelCount = (uint16_t)infos.size();
  TCP_WriteCommand(peer, ID, Protocol_S2C_t::ChannelList, channel_list);
  if (!infos.empty()) {
    TCP_write_DynamicPointer(peer, infos.data(), infos.size() * sizeof(Protocol_S2C_t::ChannelInfo_t));
  }
}

// sessions stay in SessionList after closing, TCP.peer is null for those
template <typename F>
void ForEachConnectedSession(F f) {
  auto nr = g_pile->SessionList.GetNodeFirst();
  while (nr != g_pile->SessionList.dst) {
    auto n = g_pile->SessionList.GetNodeByReference(nr);
    if (n->data.TCP.peer != nullptr && n->data.TCP.Crypto.ready) {
      f(n->data.TCP.peer, Protocol_SessionID_t(nr));
    }
    nr = n->NextNodeReference;
  }
}

void Channel_BroadcastSessionList(Protocol_ChannelID_t ChannelID) {
  ForEachConnectedSession([&](NET_TCP_peer_t *peer, Protocol_SessionID_t Viewer) {
    Channel_SendSessionList(peer, 0, ChannelID, Viewer);
  });
}

void Channel_BroadcastChannelList() {
  ForEachConnectedSession([](NET_TCP_peer_t *peer, Protocol_SessionID_t Viewer) {
    Channel_SendChannelList(peer, 0, Viewer);
  });
}

void NotifyChannelListChanged() {
  auto nr = g_pile->SessionList.GetNodeFirst();
  while (nr != g_pile->SessionList.dst) {
    auto n = g_pile->SessionList.GetNodeByReference(nr);
    
    if (n->data.AccountID != Protocol_AccountID_t::GetInvalid()) {
      // can send refresh notify
    }
    
    nr = n->NextNodeReference;
  }
}

void NotifyChannelSessionListChanged(Protocol_ChannelID_t ChannelID) {
  if (IsChannelInvalid(ChannelID)) return;
  
  auto& Channel = g_pile->ChannelList[ChannelID];
  
  auto nr = Channel.SessionList.GetNodeFirst();
  while (nr != Channel.SessionList.dst) {
    auto n = Channel.SessionList.GetNodeByReference(nr);
    
    
    nr = n->NextNodeReference;
  }
}