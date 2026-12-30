#include "common.h"

#ifndef set_Verbose
  #define set_Verbose 0
#endif

#define TWriteErrorClient(...) _print(FD_ERR, "[ErrorClient] " __VA_ARGS__)

void TCP_WriteCommand(NET_TCP_peer_t *peer, uint32_t ID, Protocol_CI_t Command, auto&&...args){
  ProtocolBasePacket_t BasePacket;
  BasePacket.ID = ID;
  BasePacket.Command = Command;
  uint8_t Buffer[sizeof(BasePacket) + (sizeof(args) + ... + 0)];
  __builtin_memcpy(Buffer, &BasePacket, sizeof(BasePacket));
  uintptr_t Offset = sizeof(BasePacket);
  ((__builtin_memcpy(&Buffer[Offset], &args, sizeof(args)), Offset += sizeof(args)), ...);
  TCP_write_DynamicPointer(peer, Buffer, sizeof(Buffer));
}

#define BLL_set_Language 1
#define BLL_set_type_node Protocol_ChannelSessionID_t::Type
#define BLL_set_prefix ChannelSessionList
#define BLL_set_declare_NodeReference 1
#define BLL_set_declare_rest 0
#define BLL_set_IsNodeRecycled 1
#define BLL_set_NodeReference_Overload_Declare \
  ChannelSessionList_NodeReference_t(Protocol_ChannelSessionID_t ID){ \
    NRI = ID; \
  }
#include <BLL/BLL.h>

#define BLL_set_Language 1
#define BLL_set_type_node Protocol_SessionChannelID_t::Type
#define BLL_set_prefix SessionChannelList
#define BLL_set_declare_NodeReference 1
#define BLL_set_declare_rest 0
#define BLL_set_IsNodeRecycled 1
#include <BLL/BLL.h>

#define BLL_set_Language 1
#define BLL_set_CPP_ConstructDestruct 1
#define BLL_set_type_node Protocol_AccountID_t::Type
#define BLL_set_prefix AccountList
#define BLL_set_declare_NodeReference 1
#define BLL_set_declare_rest 0
#define BLL_set_IsNodeRecycled 1
#define BLL_set_NodeReference_Overload_Declare \
  AccountList_NodeReference_t(Protocol_AccountID_t ID){ \
    NRI = ID; \
  }
#include <BLL/BLL.h>

#define BLL_set_Language 1
#define BLL_set_CPP_ConstructDestruct 1
#define BLL_set_type_node Protocol_SessionID_t::Type
#define BLL_set_prefix SessionList
#define BLL_set_declare_NodeReference 1
#define BLL_set_declare_rest 0
#define BLL_set_IsNodeRecycled 1
#define BLL_set_NodeReference_Overload_Declare \
  SessionList_NodeReference_t(Protocol_SessionID_t ID){ \
    NRI = ID; \
  }
#include <BLL/BLL.h>

#define BLL_set_Language 1
#define BLL_set_CPP_ConstructDestruct 1
#define BLL_set_type_node Protocol_ChannelID_t::Type
#define BLL_set_prefix ChannelList
#define BLL_set_declare_NodeReference 1
#define BLL_set_declare_rest 0
#define BLL_set_IsNodeRecycled 1
#define BLL_set_NodeReference_Overload_Declare \
  ChannelList_NodeReference_t(Protocol_ChannelID_t ID){ \
    NRI = ID; \
  }
#include <BLL/BLL.h>

#define BLL_set_Language 1
#define BLL_set_type_node Protocol_ChannelSessionID_t::Type
#define BLL_set_prefix ChannelSessionList
#define BLL_set_declare_NodeReference 0
#define BLL_set_declare_rest 1
#define BLL_set_NodeData \
  Protocol_SessionID_t SessionID; \
  SessionChannelList_NodeReference_t SessionChannelID; \
  /* came into this channel by a link, and by which: see Link.h */ \
  bool ByLink; \
  std::array<uint8_t, 32> ByHash;
#define BLL_set_IsNodeRecycled 1
#include <BLL/BLL.h>

#define BLL_set_Language 1
#define BLL_set_type_node Protocol_SessionChannelID_t::Type
#define BLL_set_prefix SessionChannelList
#define BLL_set_declare_NodeReference 0
#define BLL_set_declare_rest 1
#define BLL_set_NodeData \
  ChannelList_NodeReference_t ChannelID; \
  ChannelSessionList_NodeReference_t ChannelSessionID;
#define BLL_set_IsNodeRecycled 1
#include <BLL/BLL.h>

#define BLL_set_Language 1
#define BLL_set_CPP_ConstructDestruct 1
#define BLL_set_type_node Protocol_AccountID_t::Type
#define BLL_set_prefix AccountList
#define BLL_set_declare_NodeReference 0
#define BLL_set_declare_rest 1
#define BLL_set_NodeData \
  uint8_t nothing_yet;
#define BLL_set_IsNodeRecycled 1
#include <BLL/BLL.h>

#define BLL_set_Language 1
#define BLL_set_CPP_ConstructDestruct 1
#define BLL_set_type_node Protocol_SessionID_t::Type
#define BLL_set_prefix SessionList
#define BLL_set_declare_NodeReference 0
#define BLL_set_declare_rest 1
#define BLL_set_NodeData \
  Protocol_AccountID_t AccountID; \
  SessionChannelList_t ChannelList; \
  struct{ \
    NET_TCP_peer_t *peer; \
    fan::network::crypto::secure_stream_t Crypto; \
  }TCP; \
  struct{ \
    NET_addr_t Address; \
    fan::network::crypto::secure_channel_t Crypto; \
    uint64_t RecoveryWindowAt; \
    uint32_t RecoverySent; \
  }UDP; \
  char Username[32]; \
  uint64_t UsernameChangedAt; \
  uint8_t Watching; \
  Protocol_ChannelID_t::Type WatchChannel; \
  Protocol_SessionID_t::Type WatchSource; \
  /* when anything last came from it (EV_nowi) */ \
  uint64_t HeardAt; \
  /* when its author key came first */ \
  uint64_t AuthorAt; \
  bool HasAuthorKey; \
  std::array<uint8_t, 32> AuthorHash; \
  uint64_t ChatWindowAt; \
  uint32_t ChatSent; \
  /* the link to this session's stream. See Link.h */ \
  bool HasLink; \
  Protocol_ChannelID_t::Type LinkChannel; \
  std::array<uint8_t, 32> LinkHash; \
  /* here only by a link so far: it is told only of the channel that led to (Channel_SendChannelList) */ \
  bool CameByLink; \
  Protocol_ChannelID_t::Type CameToChannel;
#define BLL_set_IsNodeRecycled 1
#include <BLL/BLL.h>

#define BLL_set_Language 1
#define BLL_set_CPP_ConstructDestruct 1
#define BLL_set_type_node Protocol_ChannelID_t::Type
#define BLL_set_prefix ChannelList
#define BLL_set_declare_NodeReference 0
#define BLL_set_declare_rest 1
#define BLL_set_NodeData \
  uint8_t Type; \
  ChannelSessionList_t SessionList; \
  uint8_t *Buffer;
#define BLL_set_IsNodeRecycled 1
#include <BLL/BLL.h>

struct ScreenShare_FrameTracker_t{
  uint64_t LastRequestAt = 0;
  uint16_t Sequence = (uint16_t)-1;
  uint16_t Expected = 0;
  uint16_t Received = 0;
  uint8_t Requests = 0;
  std::bitset<0x1000> Got;
};

/* what the server keeps of one session's video in a channel: its frames for resends, and which frames are whole */
struct ScreenShare_Stream_t{
  std::unordered_map<uint16_t, std::vector<std::vector<uint8_t>>> SentPackets;
  // payload bytes held in SentPackets
  size_t SentBytes = 0;
  std::array<ScreenShare_FrameTracker_t, 8> Frames;
};

struct Channel_ScreenShare_Data_t{
  uint8_t Flag = 0;
  Protocol_SessionID_t HostSessionID;
  /* one entry for every session that sends video into the channel, the host is just the usual one */
  std::unordered_map<uint32_t, ScreenShare_Stream_t> Streams;
  /* the sessions sharing now, in the order they started, never more than 8 */
  std::vector<uint32_t> Streamers;
  /* sessions that say so themselves when they start and stop. The others (older clients) count as sharing
     while video comes from them */
  std::vector<uint32_t> Announced;
  /* sharers other than the host who let their viewers use their mouse and keyboard, the host's own is in Flag */
  std::vector<uint32_t> ControlSharers;
  std::vector<uint32_t> Voice;
  std::vector<uint32_t> VoiceAware;
  /* who in the voice chat muted their microphone, and the sessions that know to be told (Joined bit 4) */
  std::vector<uint32_t> VoiceMuted;
  std::vector<uint32_t> VoiceMutedAware;
  /* the chat: the last ChatHistoryMax messages, for those who join later, and the sessions that asked for it
     (Channel_Chat_Probe). Only those get chat, an older client would not know the messages */
  std::deque<Protocol_S2C_t::Channel_Chat_Message_t> ChatHistory;
  /* pinned messages ("[pin #id] ..." in the chat) with the message that pinned them, kept after they leave the
     history so a later joiner still sees them. HasOriginal is false when the pinned one was gone already */
  struct ChatPinned_t{
    uint32_t Id = 0; /* the pinned message's */
    bool HasOriginal = false;
    Protocol_S2C_t::Channel_Chat_Message_t Original;
    Protocol_S2C_t::Channel_Chat_Message_t Pin;
  };
  std::vector<ChatPinned_t> ChatPinned;
  /* who wrote a message, by the keyed hash of its client's author key (Session_AuthorKey). A message with one here
     is edited or deleted only by that client, whatever session it is in now; one without, by its session */
  std::unordered_map<uint32_t, std::array<uint8_t, 32>> ChatAuthors;
  std::vector<uint32_t> ChatAware;
  /* the sessions that asked for the drawings (Channel_Draw with a Hello) */
  std::vector<uint32_t> DrawAware;
  uint32_t ChatNextId = 1;
  /* the channel's password is not kept, only a keyed hash of it */
  bool HasPassword = false;
  std::array<uint8_t, 32> PasswordHash{};
  /* who made it, by name. The channel stays when its host leaves: it is shown under this name */
  char OwnerName[32] = {};
  /* and by the hash of its author key: that client becomes its host again on joining, whatever its name is now. A
     channel without one (from before it, or made by an older client) goes to the one with OwnerName */
  bool HasOwnerHash = false;
  std::array<uint8_t, 32> OwnerHash{};
  /* who the host put out, by the hash of the author key, and until when (EV_nowi) */
  struct Removed_t{
    std::array<uint8_t, 32> Author{};
    uint64_t Until = 0;
  };
  std::vector<Removed_t> Removed;
  /* the name the host gave it (Channel_Rename), shown instead of OwnerName */
  char Title[32] = {};
  /* the links into it, kept while their makers are away. See Link.h */
  struct Link_t{
    std::array<uint8_t, 32> Hash{};
    std::array<uint8_t, 32> Author{}; /* its maker, by the hash of its author key: nobody else sets or ends it */
    uint64_t SeenAt = 0; /* when its maker was last here with it, seconds since 1970 */
  };
  std::vector<Link_t> Links;
};

struct pile_t{
  EV_t listener;

  NET_TCP_t *TCP;

  NET_TCP_extid_t extid;

  /* need to be unique to every server */
  /* user will hash secure things with it */
  uint8_t ServerRandom[HASH_SHA512_size];

  fan::network::crypto::x25519_key_t StaticPrivate;
  fan::network::crypto::x25519_key_t StaticPublic;

  SessionList_t SessionList;
  AccountList_t AccountList;
  ChannelList_t ChannelList;

  NET_socket_t udp;

  uint8_t Input[0x1000];
  uintptr_t InputSize;
};

pile_t *g_pile;

Protocol_SessionID_t::Protocol_SessionID_t(auto p){
  static_assert(__is_type_same<decltype(p), SessionList_NodeReference_t>);
  *this = *(decltype(this))&p;
}
Protocol_SessionID_t::Protocol_SessionID_t(
  auto ChannelID,
  auto ChannelSessionID
){
  static_assert(__is_type_same<decltype(ChannelID), Protocol_ChannelID_t>);
  static_assert(__is_type_same<decltype(ChannelSessionID), Protocol_ChannelSessionID_t>);
  *this = *(decltype(this))&g_pile->ChannelList[ChannelID].SessionList[ChannelSessionID].SessionID;
}
Protocol_ChannelID_t::Protocol_ChannelID_t(auto p){
  static_assert(__is_type_same<decltype(p), ChannelList_NodeReference_t>);
  *this = *(decltype(this))&p;
}
Protocol_ChannelSessionID_t::Protocol_ChannelSessionID_t(auto p){
  static_assert(__is_type_same<decltype(p), ChannelSessionList_NodeReference_t>);
  *this = *(decltype(this))&p;
}

/* peer state enums */
enum{
  PeerState_Idle_e,
  PeerState_Waitting_BasePacket_e,
  PeerState_Waitting_Data_e
};

struct TCPMain_SockData_t{
  NET_TCP_layerid_t ReadLayerID;
};
struct TCPMain_PeerData_t{
  Protocol_SessionID_t SessionID;
  uint8_t state;
  uint32_t iBuffer;
  uint8_t *Buffer;
};
