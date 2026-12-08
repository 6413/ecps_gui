/* Profiles: a short bio and a small picture per user, kept with the keyed hash of the client's author key
   (Session_AuthorKey), so they stay the same over restarts and reconnects and belong to the messages written
   before too. Saved in profiles.dat next to channels.dat. Only clients that asked (Profile_Query) get anything
   about them, an older client never sees a message it doesn't know */

struct Profile_t{
  uint32_t Id = 0;
  uint32_t Revision = 0;
  std::string Bio;
  std::vector<uint8_t> Picture;
};
static std::map<std::array<uint8_t, 32>, Profile_t> g_Profiles;
static uint32_t g_ProfileNextId = 1;
/* a picture on its way in, per session */
struct ProfileUpload_t{
  uint32_t Total = 0;
  std::vector<uint8_t> Data;
};
static std::unordered_map<uint32_t, ProfileUpload_t> g_ProfileUploads;
/* the sessions that asked about profiles: they are told when one changes */
static std::unordered_set<uint32_t> g_ProfileAware;
static constexpr const char *ProfileStateFile = "profiles.dat";
static constexpr char ProfileStateMagic[8] = {'E', 'C', 'P', 'S', 'P', 'F', '0', '1'};
static constexpr size_t ProfileCountMax = 4096;

void Profile_SessionClosed(Protocol_SessionID_t SessionID){
  g_ProfileUploads.erase((uint32_t)SessionID.i);
  g_ProfileAware.erase((uint32_t)SessionID.i);
}

void Profile_Save(){
  std::string temporary = std::string(ProfileStateFile) + ".tmp";
  std::FILE *file = std::fopen(temporary.c_str(), "wb");
  if(!file){
    fan::print("profiles: can't write", ProfileStateFile);
    return;
  }
  uint32_t count = (uint32_t)g_Profiles.size();
  bool ok = std::fwrite(ProfileStateMagic, 1, sizeof(ProfileStateMagic), file) == sizeof(ProfileStateMagic) &&
    std::fwrite(&g_ProfileNextId, sizeof(g_ProfileNextId), 1, file) == 1 &&
    std::fwrite(&count, sizeof(count), 1, file) == 1;
  for(const auto &[Hash, Profile] : g_Profiles){
    uint16_t BioLength = (uint16_t)Profile.Bio.size();
    uint32_t PictureSize = (uint32_t)Profile.Picture.size();
    ok = ok && std::fwrite(Hash.data(), 1, Hash.size(), file) == Hash.size() &&
      std::fwrite(&Profile.Id, sizeof(Profile.Id), 1, file) == 1 &&
      std::fwrite(&Profile.Revision, sizeof(Profile.Revision), 1, file) == 1 &&
      std::fwrite(&BioLength, sizeof(BioLength), 1, file) == 1 &&
      std::fwrite(Profile.Bio.data(), 1, BioLength, file) == BioLength &&
      std::fwrite(&PictureSize, sizeof(PictureSize), 1, file) == 1 &&
      std::fwrite(Profile.Picture.data(), 1, PictureSize, file) == PictureSize;
  }
  std::fflush(file);
  bool closed = std::fclose(file) == 0;
  if(ok && closed){
    std::remove(ProfileStateFile);
    if(std::rename(temporary.c_str(), ProfileStateFile) != 0){
      fan::print("profiles: can't replace", ProfileStateFile);
      std::remove(temporary.c_str());
    }
  }
  else{
    std::remove(temporary.c_str());
    fan::print("profiles: save failed");
  }
}

void Profile_Load(){
  std::FILE *file = std::fopen(ProfileStateFile, "rb");
  if(!file){
    return;
  }
  char magic[sizeof(ProfileStateMagic)] = {};
  uint32_t count = 0;
  uint32_t next_id = 1;
  bool ok = std::fread(magic, 1, sizeof(magic), file) == sizeof(magic) &&
    std::memcmp(magic, ProfileStateMagic, sizeof(magic)) == 0 &&
    std::fread(&next_id, sizeof(next_id), 1, file) == 1 &&
    std::fread(&count, sizeof(count), 1, file) == 1 && count <= ProfileCountMax;
  std::map<std::array<uint8_t, 32>, Profile_t> profiles;
  for(uint32_t i = 0; ok && i < count; ++i){
    std::array<uint8_t, 32> Hash;
    Profile_t Profile;
    uint16_t BioLength = 0;
    uint32_t PictureSize = 0;
    ok = std::fread(Hash.data(), 1, Hash.size(), file) == Hash.size() &&
      std::fread(&Profile.Id, sizeof(Profile.Id), 1, file) == 1 &&
      std::fread(&Profile.Revision, sizeof(Profile.Revision), 1, file) == 1 &&
      std::fread(&BioLength, sizeof(BioLength), 1, file) == 1 && BioLength <= Protocol::ProfileBioMax;
    if(ok){
      Profile.Bio.resize(BioLength);
      ok = std::fread(Profile.Bio.data(), 1, BioLength, file) == BioLength &&
        std::fread(&PictureSize, sizeof(PictureSize), 1, file) == 1 && PictureSize <= Protocol::ProfilePictureMax;
    }
    if(ok){
      Profile.Picture.resize(PictureSize);
      ok = std::fread(Profile.Picture.data(), 1, PictureSize, file) == PictureSize;
    }
    if(ok){
      next_id = std::max(next_id, Profile.Id + 1);
      profiles[Hash] = std::move(Profile);
    }
  }
  std::fclose(file);
  if(!ok){
    fan::print("profiles: could not read", ProfileStateFile);
    return;
  }
  g_Profiles = std::move(profiles);
  g_ProfileNextId = std::max<uint32_t>(next_id, 1);
  fan::print("profiles: loaded", g_Profiles.size());
}

const Profile_t *Profile_OfHash(const std::array<uint8_t, 32> &Hash){
  auto Found = g_Profiles.find(Hash);
  return Found == g_Profiles.end() ? nullptr : &Found->second;
}

void Profile_SendLink(Protocol_SessionID_t SessionID, uint8_t Kind, Protocol_ChannelID_t ChannelID, uint32_t Value, const Profile_t *Profile){
  Protocol_S2C_t::Profile_Link_t Link;
  Link.Kind = Kind;
  Link.ChannelID = ChannelID;
  Link.Value = Value;
  Link.ProfileID = Profile ? Profile->Id : 0;
  Link.Revision = Profile ? Profile->Revision : 0;
  Session::WriteCommand(SessionID, 0, Protocol_S2C_t::Profile_Link, Link);
}

void Profile_SendData(Protocol_SessionID_t SessionID, const Profile_t &Profile){
  Protocol_S2C_t::Profile_Data_t Data;
  std::memset(&Data, 0, sizeof(Data));
  Data.ProfileID = Profile.Id;
  Data.Revision = Profile.Revision;
  Data.Total = (uint32_t)Profile.Picture.size();
  Data.BioLength = (uint16_t)std::min(Profile.Bio.size(), sizeof(Data.Bio));
  std::memcpy(Data.Bio, Profile.Bio.data(), Data.BioLength);
  uint32_t Offset = 0;
  do{
    Data.Offset = Offset;
    Data.Size = (uint16_t)std::min<size_t>(Profile.Picture.size() - Offset, sizeof(Data.Data));
    std::memcpy(Data.Data, Profile.Picture.data() + Offset, Data.Size);
    Session::WriteCommand(SessionID, 0, Protocol_S2C_t::Profile_Data, Data);
    Offset += Data.Size;
  }while(Offset < Profile.Picture.size());
}

/* a Profile_Query over udp */
void Profile_Query(Protocol_SessionID_t SessionID, uint8_t Kind, Protocol_ChannelID_t ChannelID, uint32_t Value){
  auto Session = &g_pile->SessionList[SessionID];
  /* the profile is kept with the author key: without it nothing yet, the client asks again */
  if(!Session->HasAuthorKey){
    return;
  }
  g_ProfileAware.insert((uint32_t)SessionID.i);
  switch(Kind){
    case Protocol::ProfileKind_Hello:{
      Profile_SendLink(SessionID, Kind, ChannelID, Value, Profile_OfHash(Session->AuthorHash));
      break;
    }
    case Protocol::ProfileKind_Session:{
      Protocol_SessionID_t Target((Protocol_SessionID_t::Type)Value);
      const Profile_t *Profile = nullptr;
      if(!Session::IsInvalid(Target) && g_pile->SessionList[Target].HasAuthorKey){
        Profile = Profile_OfHash(g_pile->SessionList[Target].AuthorHash);
      }
      Profile_SendLink(SessionID, Kind, ChannelID, Value, Profile);
      break;
    }
    case Protocol::ProfileKind_Message:{
      if(IsChannelInvalid(ChannelID)){
        break;
      }
      auto Channel = &g_pile->ChannelList[ChannelID];
      if(Channel->Type != Protocol::ChannelType_ScreenShare_e){
        break;
      }
      auto ChannelData = (Channel_ScreenShare_Data_t *)Channel->Buffer;
      const Profile_t *Profile = nullptr;
      auto Author = ChannelData->ChatAuthors.find(Value);
      if(Author != ChannelData->ChatAuthors.end()){
        Profile = Profile_OfHash(Author->second);
      }
      Profile_SendLink(SessionID, Kind, ChannelID, Value, Profile);
      break;
    }
    case Protocol::ProfileKind_Data:{
      for(const auto &[Hash, Profile] : g_Profiles){
        if(Profile.Id == Value){
          Profile_SendData(SessionID, Profile);
          break;
        }
      }
      break;
    }
  }
}

/* a piece of the session's own profile (Profile_Set) */
void Profile_Set(Protocol_SessionID_t SessionID, const Protocol_C2S_t::Profile_Set_t &Request){
  auto Session = &g_pile->SessionList[SessionID];
  uint32_t Id = (uint32_t)SessionID.i;
  if(!Session->HasAuthorKey || Request.Total > Protocol::ProfilePictureMax || Request.Size > sizeof(Request.Data) ||
    Request.BioLength > sizeof(Request.Bio)){
    g_ProfileUploads.erase(Id);
    return;
  }
  auto &Upload = g_ProfileUploads[Id];
  if(Request.Offset == 0){
    Upload.Total = Request.Total;
    Upload.Data.clear();
  }
  if(Request.Total != Upload.Total || Request.Offset != Upload.Data.size() ||
    (size_t)Request.Offset + Request.Size > Request.Total){
    g_ProfileUploads.erase(Id);
    return;
  }
  Upload.Data.insert(Upload.Data.end(), Request.Data, Request.Data + Request.Size);
  if(Upload.Data.size() < Upload.Total){
    return;
  }
  std::string Bio;
  for(uint16_t i = 0; i < Request.BioLength; ++i){
    unsigned char c = (unsigned char)Request.Bio[i];
    if(c == 0){
      break;
    }
    Bio += (c < 0x20 && c != '\n') || c == 0x7f ? ' ' : (char)c;
  }
  auto Found = g_Profiles.find(Session->AuthorHash);
  if(Found == g_Profiles.end()){
    if(g_Profiles.size() >= ProfileCountMax){
      g_ProfileUploads.erase(Id);
      return;
    }
    Found = g_Profiles.emplace(Session->AuthorHash, Profile_t{}).first;
    Found->second.Id = g_ProfileNextId++;
  }
  auto &Profile = Found->second;
  bool Same = Profile.Bio == Bio && Profile.Picture == Upload.Data;
  if(!Same){
    Profile.Bio = std::move(Bio);
    Profile.Picture = std::move(Upload.Data);
    ++Profile.Revision;
    Profile_Save();
  }
  g_ProfileUploads.erase(Id);
  /* the one who set it learns its id now; the others that it changed */
  Profile_SendLink(SessionID, Protocol::ProfileKind_Hello, Protocol_ChannelID_t((Protocol_ChannelID_t::Type)0), 0, &Profile);
  if(Same){
    return;
  }
  for(uint32_t Member : g_ProfileAware){
    Protocol_SessionID_t Target((Protocol_SessionID_t::Type)Member);
    if(Member == Id || Session::IsInvalid(Target)){
      continue;
    }
    Profile_SendLink(Target, Protocol::ProfileKind_Data, Protocol_ChannelID_t((Protocol_ChannelID_t::Type)0), Profile.Id, &Profile);
  }
}
