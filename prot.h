#pragma pack(push, 1)

struct Protocol_SessionID_t {
  typedef uint32_t Type;
  Type i;
  operator Type&() { return i; }
  Protocol_SessionID_t() = default;
#ifndef __ecps_client
  Protocol_SessionID_t(auto);
  Protocol_SessionID_t(auto, auto);
#endif
  Protocol_SessionID_t(Type v) : i(v) {}
  bool operator==(Protocol_SessionID_t SessionID){
    return (Type)*this == (Type)SessionID;
  }
};
struct Protocol_AccountID_t {
  typedef uint32_t Type;
  Type i;
  operator Type& () { return i; }
  Protocol_AccountID_t() = default;
  Protocol_AccountID_t(Type v) : i(v) {}
  static Protocol_AccountID_t GetInvalid(){
    Protocol_AccountID_t r;
    r = (Type)-1;
    return r;
  }
};
struct Protocol_ChannelID_t {
  typedef uint16_t Type;
  Type i;
  operator Type& () { return i; }
  Protocol_ChannelID_t() = default;
  Protocol_ChannelID_t(Type v) : i(v) {}
#ifndef __ecps_client
  Protocol_ChannelID_t(auto p);
#endif
  void invalidate() { i = (uint16_t)-1; }
};
struct Protocol_ChannelSessionID_t {
  typedef uint32_t Type;
  Type i;
  operator Type& () { return i; }
  Protocol_ChannelSessionID_t() = default;
  Protocol_ChannelSessionID_t(Type v) : i(v) {}
#ifndef __ecps_client
  Protocol_ChannelSessionID_t(auto p);
#endif
};
struct Protocol_SessionChannelID_t {
  typedef Protocol_ChannelID_t::Type Type;
  Type i;
  operator Type& () { return i; }
  Protocol_SessionChannelID_t() = default;
  Protocol_SessionChannelID_t(Type v) : i(v) {}
};

typedef uint16_t Protocol_CI_t;

struct ProtocolBasePacket_t{
  uint32_t ID;
  Protocol_CI_t Command;
};

struct channel_list_info_t {
  Protocol_ChannelID_t channel_id;
  uint8_t type;
  uint32_t user_count;
  std::string name;
  bool is_password_protected;
  Protocol_SessionID_t host_session_id;
};

struct session_info_t {
  Protocol_SessionID_t session_id;
  Protocol_ChannelSessionID_t channel_session_id;
  Protocol_AccountID_t account_id;
  std::string username;
  bool is_host;
  uint64_t joined_at;
};

struct tcp {
  struct ProtocolBasePacket_t {
    uint32_t ID;
    Protocol_CI_t Command;
  };
};

struct udp {
  struct BasePacket_t {
    Protocol_SessionID_t SessionID;
    uint32_t ID;
    uint64_t Nonce;
    Protocol_CI_t Command;
  };
};

struct ProtocolChannel {
  struct ScreenShare {
    struct ChannelFlag {
      using _t = uint8_t;
      // an enum, not static constexpr members: MSVC crashed (C1001) reading those back from the client module
      enum : _t {
        InputControl = 0x01,
        ResetIDR = 0x01 << 1,
        // the host lets viewers play MIDI on its machine. Own flag, so it works without a stream and without
        // letting the viewer drive the mouse and keyboard
        MidiControl = 0x01 << 2,
        // viewer to sharer, once a second while it loses packets: the high byte of the flag is the loss in percent.
        // The sharer lowers its bitrate until the reports stop. The server passes the flag on as it is, older
        // sharers don't look at this bit
        LossReport = 0x01 << 3,
        // server to viewer: InputControl is that of the one it watches, who gets its input too. Without it (an older
        // server) both are the channel's host
        OfWatched = 0x01 << 4,
      };
    };
    struct StreamHeadFlag {
      using _t = uint8_t;
      // IntraRefresh: the sharer's encoder renews the picture a part at a time, so a viewer that lost a frame can
      // decode on (the damage is painted over) instead of freezing until a keyframe
      enum : _t { KeyFrame = 0x01, IntraRefresh = 0x02 };
    };
  };
};

struct Protocol {
  inline static constexpr const char* CryptoContext = "ecps udp v1";
  // file transfer: end-to-end between two clients, the server only relays the sealed chunks
  inline static constexpr const char* FileCryptoContext = "ecps file v1";
  inline static constexpr uint32_t FileChunkSize = 4096;
  inline static constexpr uint32_t FileNameSize = 128;
  inline static constexpr uint32_t ChannelType_Amount = 1;
  enum {
    ChannelType_ScreenShare_e
  };
  const uint8_t* ChannelType_Text[ChannelType_Amount] = {
    (const uint8_t*)"ScreenShare"
  };

  enum class KickedFromChannel_Reason_t : uint8_t {
    Unknown,
    ChannelIsClosed,
    Removed /* by the host */
  };
  inline static const char* KickedFromChannel_Reason_String[] = {
    "Unknown",
    "ChannelIsClosed",
    "Removed"
  };

  enum class JoinChannel_Error_Reason_t : uint8_t {
    InvalidChannelType,
    InvalidChannelID,
    PasswordRequired,
    WrongPassword,
    LinkInactive,
    TooManyTries, /* wrong passwords: not looked at for a while, right or wrong */
    Removed,      /* the host put this one out a moment ago */
    ChannelLimit  /* no more channels for this one, or on this server */
  };
  inline static const char* JoinChannel_Error_Reason_String[] = {
    "InvalidChannelType",
    "InvalidChannelID",
    "PasswordRequired",
    "WrongPassword",
    "LinkInactive",
    "TooManyTries",
    "Removed",
    "ChannelLimit"
  };
  static const char* JoinChannel_Error_Text(JoinChannel_Error_Reason_t Reason) {
    std::size_t i = (std::size_t)Reason;
    return i < std::size(JoinChannel_Error_Reason_String) ? JoinChannel_Error_Reason_String[i] : "Unknown";
  }
  static constexpr std::size_t ChannelPasswordMax = 64;
  // the secret in a stream link, and the server's own web address the link starts with
  static constexpr std::size_t LinkKeySize = 16;
  static constexpr std::size_t LinkAddressMax = 96;
  // a chat message's text, UTF-8. Longer text goes as a file
  static constexpr std::size_t ChatTextMax = 1024;
  // the messages a channel keeps for those who join later
  static constexpr std::size_t ChatHistoryMax = 100;
  // drawing on a shared screen: the points in one Channel_Draw, and what its Flags mean
  static constexpr std::size_t DrawPointsMax = 32;
  static constexpr uint8_t DrawFlag_End = 1;   /* the line ends with this piece */
  static constexpr uint8_t DrawFlag_Clear = 2; /* wipes every drawing on the screen */
  static constexpr uint8_t DrawFlag_Hello = 4; /* asks for the drawings, and the server's answer to that */
  // a user's profile: a short bio (UTF-8) and a small picture (WebP), the picture in pieces of ProfileChunkMax
  static constexpr std::size_t ProfileBioMax = 200;
  static constexpr std::size_t ProfileChunkMax = 4096;
  static constexpr std::size_t ProfilePictureMax = 65536;
  // Profile_Query and Profile_Link: what is asked or told
  static constexpr uint8_t ProfileKind_Hello = 0;   /* has the server profiles; answered once it has the author key */
  static constexpr uint8_t ProfileKind_Session = 1; /* whose profile a session has */
  static constexpr uint8_t ProfileKind_Message = 2; /* whose profile wrote a chat message */
  static constexpr uint8_t ProfileKind_Data = 3;    /* the profile itself (Profile_Data); in a Profile_Link: it changed */
  enum class LoginType_t : uint8_t {
    Anonymous
  };

  enum class SetUsername_Result_t : uint8_t {
    Ok,
    Taken,
    Invalid,
    TooFast
  };
};

struct ProtocolUDP {
  struct BasePacket_t {
    Protocol_SessionID_t SessionID;
    uint32_t ID;
    uint64_t Nonce;
    Protocol_CI_t Command;
  };
  struct C2S_t : __dme_inherit(C2S_t) {
    __dme(KeepAlive);
    __dme(Channel_ScreenShare_Host_StreamData,
      Protocol_ChannelID_t ChannelID;
      Protocol_ChannelSessionID_t ChannelSessionID;
    );
    __dme(Channel_ScreenShare_RecoveryRequest,
      Protocol_ChannelID_t ChannelID;
      Protocol_ChannelSessionID_t ChannelSessionID;
    );
    __dme(Channel_ScreenShare_Host_AudioData,
      Protocol_ChannelID_t ChannelID;
      Protocol_ChannelSessionID_t ChannelSessionID;
    );
    __dme(Channel_Voice_Data,
      Protocol_ChannelID_t ChannelID;
      Protocol_ChannelSessionID_t ChannelSessionID;
    );
    /* asks for the channel's chat: the server answers over tcp with its history and Channel_Chat_History_End, and
       sends the chat to this session from then on. A server without chat ignores it, so a client asks this first
       and only sends chat to a server that answered */
    __dme(Channel_Chat_Probe,
      Protocol_ChannelID_t ChannelID;
      Protocol_ChannelSessionID_t ChannelSessionID;
    );
    /* the host names its channel, an empty name gives back the host's own. The new channel list shows it. A server
       without names ignores it, so it goes over udp and is sent again until the list has the name */
    __dme(Channel_Rename,
      Protocol_ChannelID_t ChannelID;
      Protocol_ChannelSessionID_t ChannelSessionID;
      char Name[32];
    );
    /* the host deletes its channel. Over udp like the rename, so a server without it ignores it, and sent again
       until the channel is gone from the list */
    __dme(Channel_Delete,
      Protocol_ChannelID_t ChannelID;
      Protocol_ChannelSessionID_t ChannelSessionID;
    );
    /* the author edits a message, or the author or the channel's host deletes one (Length 0 is a delete). The ones
       that asked for the chat are told. Also over udp, an older server ignores it and the message stays */
    __dme(Channel_Chat_Change,
      Protocol_ChannelID_t ChannelID;
      Protocol_ChannelSessionID_t ChannelSessionID;
      uint32_t MessageId;
      uint16_t Length;
      char Text[Protocol::ChatTextMax];
    );
    /* a piece of a line drawn on the screen of Source (the one this client watches, or its own), or a Clear. Points
       are X, Y pairs that run 0..65535 across the screen, each piece starts where the one before ended so a lost
       one leaves only a gap. Count 0 with DrawFlag_Hello asks to get the drawings: the server answers with a Hello
       and sends them from then on. An older server ignores it, the client then shows no pen */
    __dme(Channel_Draw,
      Protocol_ChannelID_t ChannelID;
      Protocol_ChannelSessionID_t ChannelSessionID;
      Protocol_SessionID_t Source;
      uint32_t StrokeID;
      uint32_t Color; /* RGBA, red in the lowest byte */
      uint8_t Width;  /* pixels on a screen 1080 high */
      uint8_t Flags;
      uint8_t Count;
      uint16_t Points[Protocol::DrawPointsMax * 2];
    );
    /* a voice listener tells a speaker (Target) how its voice arrives: Loss in percent over the last second, and up
       to Count packets (their Sequence) that did not come, to be sent again. The speaker sends more copies of each
       packet when the loss is high. An older server ignores it, the speaker then keeps its usual copies */
    __dme(Channel_Voice_Feedback,
      Protocol_ChannelID_t ChannelID;
      Protocol_ChannelSessionID_t ChannelSessionID;
      Protocol_SessionID_t Target;
      uint8_t Loss;
      uint8_t Count;
      uint16_t Missing[16];
    );
    /* who wrote a chat message, over restarts and reconnects: a secret of the client's own, kept in its config. The
       server keeps only a keyed hash of it with each message the session sends, so the same client can still edit
       or delete its messages from a later session. Sent with every keep alive; an older server ignores it */
    __dme(Session_AuthorKey,
      uint8_t Key[32];
    );
    /* profiles, by the author key: Kind ProfileKind_Hello asks whether the server has them, a newer one answers
       with a Profile_Link over tcp once it has this session's author key, and only then does the client send
       Profile_Set. Kind Session asks for the profile of session Value, Kind Message for the one that wrote message
       Value in ChannelID's chat (a Profile_Link each), Kind Data for profile Value itself (Profile_Data). Sent
       again when no answer comes; an older server ignores all of it */
    __dme(Profile_Query,
      uint8_t Kind;
      Protocol_ChannelID_t ChannelID;
      uint32_t Value;
    );
    /* a link to this session's stream: whoever has Key gets into this channel without its password and watches this
       session. The client makes the key, the server keeps only a keyed hash of it, with the channel: the link works
       while this session is away. It goes with every keep alive while the link is on, which also tells those who came
       by it which session to watch. On 0 ends it and sends out those who came by it. Answered with a Channel_Link over tcp, an older
       server ignores it */
    __dme(Channel_Link_Set,
      Protocol_ChannelID_t ChannelID;
      Protocol_ChannelSessionID_t ChannelSessionID;
      uint8_t On;
      uint8_t Key[Protocol::LinkKeySize];
    );
    /* the host puts Target out of its channel, who can't come back for ten minutes. Over udp like the delete, an
       older server ignores it, and sent again until Target is gone from the list */
    __dme(Channel_Remove,
      Protocol_ChannelID_t ChannelID;
      Protocol_ChannelSessionID_t ChannelSessionID;
      Protocol_SessionID_t Target;
    );
  }C2S;
  struct S2C_t : __dme_inherit(S2C_t) {
    __dme(KeepAlive);
    __dme(Channel_ScreenShare_View_StreamData,
      Protocol_ChannelID_t ChannelID;
    );
    __dme(Channel_ScreenShare_RecoveryRequest,
      Protocol_ChannelID_t ChannelID;
    );
    __dme(Channel_ScreenShare_View_AudioData,
      Protocol_ChannelID_t ChannelID;
    );
    __dme(Channel_Voice_Data,
      Protocol_ChannelID_t ChannelID;
      Protocol_SessionID_t SessionID;
    );
    /* C2S Channel_Voice_Feedback passed on to the speaker, Source is the listener */
    __dme(Channel_Voice_Feedback,
      Protocol_ChannelID_t ChannelID;
      Protocol_SessionID_t Source;
      uint8_t Loss;
      uint8_t Count;
      uint16_t Missing[16];
    );
  }S2C;
};

// Message metadata lives next to the messages so senders do not keep their own copies of retry counts and
// server-support rules. A message an old server does not know is simply ignored, never answered with an error.
struct Protocol_MessageTraits {
  template <typename Message>
  static constexpr int retries() {
    if constexpr (std::is_same_v<Message, ProtocolUDP::C2S_t::Channel_Chat_Probe_t>) return 5;
    else if constexpr (std::is_same_v<Message, ProtocolUDP::C2S_t::Channel_Rename_t>) return 10;
    else if constexpr (std::is_same_v<Message, ProtocolUDP::C2S_t::Channel_Delete_t>) return 10;
    else if constexpr (std::is_same_v<Message, ProtocolUDP::C2S_t::Channel_Chat_Change_t>) return 10;
    else if constexpr (std::is_same_v<Message, ProtocolUDP::C2S_t::Channel_Draw_t>) return 5;
    else return 0;
  }
  template <typename Message>
  static constexpr bool optional() {
    return retries<Message>() > 0;
  }
  template <typename Message>
  static constexpr const char* name() {
    if constexpr (std::is_same_v<Message, ProtocolUDP::C2S_t::Channel_Chat_Probe_t>) return "Channel_Chat_Probe";
    else if constexpr (std::is_same_v<Message, ProtocolUDP::C2S_t::Channel_Rename_t>) return "Channel_Rename";
    else if constexpr (std::is_same_v<Message, ProtocolUDP::C2S_t::Channel_Delete_t>) return "Channel_Delete";
    else if constexpr (std::is_same_v<Message, ProtocolUDP::C2S_t::Channel_Chat_Change_t>) return "Channel_Chat_Change";
    else if constexpr (std::is_same_v<Message, ProtocolUDP::C2S_t::Channel_Draw_t>) return "Channel_Draw";
    else return "";
  }
};

struct Protocol_C2S_t : __dme_inherit(Protocol_C2S_t){
  __dme(KeepAlive);

  __dme(KeyExchange,
    uint8_t ClientPublic[32];
  );
  
  __dme(Request_Login,
    Protocol::LoginType_t Type;
  );
  
  __dme(CreateChannel,
    uint8_t Type;
  );
  
  __dme(JoinChannel,
    Protocol_ChannelID_t ChannelID;
  );
  
  __dme(QuitChannel,
    Protocol_ChannelID_t ChannelID;
    Protocol_ChannelSessionID_t ChannelSessionID;
  );
  
  __dme(RequestChannelList,
    uint8_t pad; // for some reason command doesnt get processed without pad in server
  );
  
  __dme(RequestChannelSessionList,
    Protocol_ChannelID_t ChannelID;
  );
  
  // Screen sharing control messages
  __dme(Channel_ScreenShare_Share_InformationToViewSetFlag,
    Protocol_ChannelID_t ChannelID;
    Protocol_ChannelSessionID_t ChannelSessionID;
    ProtocolChannel::ScreenShare::ChannelFlag::_t Flag;
  );
  
  __dme(Channel_ScreenShare_Share_InformationToViewMouseCoordinate,
    Protocol_ChannelID_t ChannelID;
    Protocol_ChannelSessionID_t ChannelSessionID;
    fan::vec2ui pos;
  );
  
  __dme(Channel_ScreenShare_View_ApplyToHostMouseCoordinate,
    Protocol_ChannelID_t ChannelID;
    Protocol_ChannelSessionID_t ChannelSessionID;
    fan::vec2si pos;
  );
  
  __dme(Channel_ScreenShare_View_ApplyToHostMouseMotion,
    Protocol_ChannelID_t ChannelID;
    Protocol_ChannelSessionID_t ChannelSessionID;
    fan::vec2si Motion;
  );
  
  __dme(Channel_ScreenShare_View_ApplyToHostMouseButton,
    Protocol_ChannelID_t ChannelID;
    Protocol_ChannelSessionID_t ChannelSessionID;
    uint8_t key;
    bool state;
    fan::vec2si pos;
  );
  
  __dme(Channel_ScreenShare_View_ApplyToHostKeyboard,
    Protocol_ChannelID_t ChannelID;
    Protocol_ChannelSessionID_t ChannelSessionID;
    uint16_t Scancode;
    bool State;
  );

  __dme(Channel_ScreenShare_ViewToShare,
    Protocol_ChannelID_t ChannelID;
    uint16_t Flag;
  );
  __dme(Channel_ScreenShare_ShareToView,
    Protocol_ChannelID_t ChannelID;
    uint16_t Flag;
  );

  // file transfer, Peer is the receiver here and the sender in the S2C copy of each message.
  // C2S and S2C layouts must stay identical, the server relays by copying the struct
  __dme(Channel_File_Offer,
    Protocol_ChannelID_t ChannelID;
    Protocol_SessionID_t Peer;
    uint32_t TransferID;
    uint64_t FileSize;
    uint8_t EphemeralPublic[32];
    char Name[128];
  );
  __dme(Channel_File_Response,
    Protocol_ChannelID_t ChannelID;
    Protocol_SessionID_t Peer;
    uint32_t TransferID;
    uint8_t Accepted;
    uint8_t EphemeralPublic[32];
  );
  __dme(Channel_File_Chunk,
    Protocol_ChannelID_t ChannelID;
    Protocol_SessionID_t Peer;
    uint32_t TransferID;
    uint64_t Index;
    uint16_t Size;
    uint8_t Data[4096];
    uint8_t Tag[16];
  );
  __dme(Channel_File_Ack,
    Protocol_ChannelID_t ChannelID;
    Protocol_SessionID_t Peer;
    uint32_t TransferID;
    uint64_t Received;
  );
  __dme(Channel_File_Cancel,
    Protocol_ChannelID_t ChannelID;
    Protocol_SessionID_t Peer;
    uint32_t TransferID;
  );

  // one MIDI channel voice message (status 0x80..0xEF) played by the host, same gate as input control
  __dme(Channel_ScreenShare_View_ApplyToHostMidi,
    Protocol_ChannelID_t ChannelID;
    Protocol_ChannelSessionID_t ChannelSessionID;
    uint8_t Status;
    uint8_t Data1;
    uint8_t Data2;
  );

  // the host's MIDI to every viewer of the channel
  __dme(Channel_ScreenShare_Share_InformationToViewMidi,
    Protocol_ChannelID_t ChannelID;
    Protocol_ChannelSessionID_t ChannelSessionID;
    uint8_t Status;
    uint8_t Data1;
    uint8_t Data2;
  );

  // the host's mouse pointer. X and Y run 0..65535 across the captured screen. Visible is 0 while the host's
  // system shows no pointer (a game hides it), the viewers hide theirs then too
  __dme(Channel_ScreenShare_Share_InformationToViewCursor,
    Protocol_ChannelID_t ChannelID;
    Protocol_ChannelSessionID_t ChannelSessionID;
    uint16_t X;
    uint16_t Y;
    uint8_t Visible;
  );

  // the name this client wants to be called. Empty goes back to the default one
  __dme(SetUsername,
    char Name[32];
  );

  // a member of a channel says it started or stopped sharing its screen into it. Any member can, not only the host
  __dme(Channel_ScreenShare_Share_StreamState,
    Protocol_ChannelID_t ChannelID;
    Protocol_ChannelSessionID_t ChannelSessionID;
    uint8_t Streaming;
  );

  // whose screen this client wants to receive in the channel. HasSource 0 means the host's, which is what clients
  // that never send this get
  __dme(Channel_ScreenShare_View_Watch,
    Protocol_ChannelID_t ChannelID;
    Protocol_ChannelSessionID_t ChannelSessionID;
    uint8_t HasSource;
    Protocol_SessionID_t Source;
  );

  // remote logs: Peer is the other client, the server only relays between two sessions of a channel.
  // C2S and S2C layouts stay identical like the file messages
  __dme(Channel_Log_Request,
    Protocol_ChannelID_t ChannelID;
    Protocol_SessionID_t Peer;
    uint8_t Enable;
  );
  __dme(Channel_Log_Status,
    Protocol_ChannelID_t ChannelID;
    Protocol_SessionID_t Peer;
    uint8_t State; // 0 denied, 1 streaming, 2 stopped
  );
  __dme(Channel_Log_Data,
    Protocol_ChannelID_t ChannelID;
    Protocol_SessionID_t Peer;
    uint64_t Seq;
    uint8_t Stream; // 1 stdout, 2 stderr
    uint16_t Size;
    uint8_t Data[1024];
  );
  __dme(Channel_Voice_Join,
    Protocol_ChannelID_t ChannelID;
    Protocol_ChannelSessionID_t ChannelSessionID;
    uint8_t Joined;
  );
  /* both come last so that the command numbers of the older ones stay as they were. A server that does not know
     them closes the connection, so they are sent only to a server that said it is new enough */
  __dme(JoinChannelPassword,
    Protocol_ChannelID_t ChannelID; /* first, so that it reads as a JoinChannel */
    char Password[Protocol::ChannelPasswordMax];
  );
  __dme(SetChannelPassword,
    Protocol_ChannelID_t ChannelID;
    char Password[Protocol::ChannelPasswordMax]; /* empty removes the password, only the host may */
  );
  /* a chat message into the channel. Sent only after the server answered Channel_Chat_Probe */
  __dme(Channel_Chat_Send,
    Protocol_ChannelID_t ChannelID;
    Protocol_ChannelSessionID_t ChannelSessionID;
    uint16_t Length;
    char Text[Protocol::ChatTextMax];
  );
  /* this client's own profile, kept with its author key. Sent only after the server answered a Profile_Query
     Hello. The picture (Total bytes, 0 = none) in order from Offset 0, the bio in every piece; done at the last */
  __dme(Profile_Set,
    uint32_t Total;
    uint32_t Offset;
    uint16_t Size;
    uint16_t BioLength;
    char Bio[Protocol::ProfileBioMax];
    uint8_t Data[Protocol::ProfileChunkMax];
  );
  /* joins the channel a stream link leads to (Channel_Link_Set). Answered like JoinChannel, and after the OK with a
     Channel_Link that says whose stream it is, session 0 while that one is away; another comes when it is back. An older server closes the connection on it */
  __dme(JoinChannelLink,
    uint8_t Key[Protocol::LinkKeySize];
  );
};

#ifndef __ecps_client
  struct ecps_backend_t;
#endif

static fan::event::task_t default_s2c_cb(ecps_backend_t& backend, const tcp::ProtocolBasePacket_t& base);

using S2C_callback_inherit_t = std::function<
  fan::event::task_t(ecps_backend_t& backend, const tcp::ProtocolBasePacket_t& base)
>;
struct S2C_callback_t : S2C_callback_inherit_t {
  using S2C_callback_inherit_t::S2C_callback_inherit_t;
  S2C_callback_t() : S2C_callback_inherit_t(default_s2c_cb) {};
};

struct Protocol_S2C_t : __dme_inherit(Protocol_S2C_t, S2C_callback_t) {
   __dme(KeepAlive);

  __dme(KeyExchange,
    uint8_t ServerEphemeral[32];
    uint8_t ServerStatic[32];
    uint8_t Confirm[16];
  );
  
  __dme(Response_Login,
    Protocol_AccountID_t AccountID;
    Protocol_SessionID_t SessionID;
  );
  
  __dme(CreateChannel_OK,
    uint8_t Type;
    Protocol_ChannelID_t ChannelID;
    Protocol_ChannelSessionID_t ChannelSessionID;
  );
  
  __dme(CreateChannel_Error,
    Protocol::JoinChannel_Error_Reason_t Reason;
  );
  
  __dme(JoinChannel_OK,
    uint8_t Type;
    Protocol_ChannelID_t ChannelID;
    Protocol_ChannelSessionID_t ChannelSessionID;
  );
  
  __dme(JoinChannel_Error,
    Protocol::JoinChannel_Error_Reason_t Reason;
  );
  
  __dme(KickedFromChannel,
    Protocol_ChannelID_t ChannelID;
    Protocol::KickedFromChannel_Reason_t Reason;
  );
  
  struct ChannelInfo_t {
    Protocol_ChannelID_t ChannelID;        // Channel's unique ID
    uint8_t Type;                          // Channel type (ScreenShare, etc.)
    uint32_t UserCount;                    // Current number of users in channel
    char Name[64];                         // Channel name (null-terminated)
    uint8_t IsPasswordProtected;           // 1 if password required, 0 if not
    Protocol_SessionID_t HostSessionID;    // Session ID of channel host/creator
  };
  
  struct SessionInfo_t {
    Protocol_SessionID_t SessionID;           // User's session ID
    Protocol_ChannelSessionID_t ChannelSessionID; // User's channel session ID
    Protocol_AccountID_t AccountID;           // User's account ID
    char Username[32];                       // Username (null-terminated)
    uint8_t IsHost;                         // 1 if user is channel host, 0 if not
    uint64_t JoinedAt;                      // Timestamp when user joined channel
  };
  
  __dme(ChannelList,
    uint16_t ChannelCount;
  );
  
  __dme(ChannelSessionList,
    Protocol_ChannelID_t ChannelID;        // Which channel this list is for
    uint16_t SessionCount;                 // Number of sessions/users in the channel
  );
  
  __dme(Channel_ScreenShare_View_InformationToViewSetFlag,
    Protocol_ChannelID_t ChannelID;
    ProtocolChannel::ScreenShare::ChannelFlag::_t Flag;
  );
  
  __dme(Channel_ScreenShare_View_InformationToViewMouseCoordinate,
    Protocol_ChannelID_t ChannelID;
    fan::vec2ui pos;
  );
  
  __dme(Channel_ScreenShare_Share_ApplyToHostMouseCoordinate,
    Protocol_ChannelID_t ChannelID;
    fan::vec2si pos;
  );
  
  __dme(Channel_ScreenShare_Share_ApplyToHostMouseMotion,
    Protocol_ChannelID_t ChannelID;
    fan::vec2si Motion;
  );
  
  __dme(Channel_ScreenShare_Share_ApplyToHostMouseButton,
    Protocol_ChannelID_t ChannelID;
    uint8_t key;
    bool state;
    fan::vec2si pos;
  );
  
  __dme(Channel_ScreenShare_Share_ApplyToHostKeyboard,
    Protocol_ChannelID_t ChannelID;
    uint16_t Scancode;
    uint8_t State;
  );

  __dme(Channel_ScreenShare_ViewToShare,
    Protocol_ChannelID_t ChannelID;
    uint16_t Flag;
  );
  __dme(Channel_ScreenShare_ShareToView,
    Protocol_ChannelID_t ChannelID;
    uint16_t Flag;
  );

  __dme(Channel_File_Offer,
    Protocol_ChannelID_t ChannelID;
    Protocol_SessionID_t Peer;
    uint32_t TransferID;
    uint64_t FileSize;
    uint8_t EphemeralPublic[32];
    char Name[128];
  );
  __dme(Channel_File_Response,
    Protocol_ChannelID_t ChannelID;
    Protocol_SessionID_t Peer;
    uint32_t TransferID;
    uint8_t Accepted;
    uint8_t EphemeralPublic[32];
  );
  __dme(Channel_File_Chunk,
    Protocol_ChannelID_t ChannelID;
    Protocol_SessionID_t Peer;
    uint32_t TransferID;
    uint64_t Index;
    uint16_t Size;
    uint8_t Data[4096];
    uint8_t Tag[16];
  );
  __dme(Channel_File_Ack,
    Protocol_ChannelID_t ChannelID;
    Protocol_SessionID_t Peer;
    uint32_t TransferID;
    uint64_t Received;
  );
  __dme(Channel_File_Cancel,
    Protocol_ChannelID_t ChannelID;
    Protocol_SessionID_t Peer;
    uint32_t TransferID;
  );

  __dme(Channel_ScreenShare_Share_ApplyToHostMidi,
    Protocol_ChannelID_t ChannelID;
    uint8_t Status;
    uint8_t Data1;
    uint8_t Data2;
  );

  __dme(Channel_ScreenShare_View_InformationToViewMidi,
    Protocol_ChannelID_t ChannelID;
    uint8_t Status;
    uint8_t Data1;
    uint8_t Data2;
  );

  __dme(Channel_ScreenShare_View_InformationToViewCursor,
    Protocol_ChannelID_t ChannelID;
    uint16_t X;
    uint16_t Y;
    uint8_t Visible;
  );

  // the answer to SetUsername, and also sent once after login with the name the server gave. Name is the
  // name the session has now, whatever Result says
  __dme(SetUsername_Result,
    uint8_t Result;
    char Name[32];
  );

  // who shares a screen in the channel right now, up to 8, in the order they started
  __dme(Channel_ScreenShare_View_Streamers,
    Protocol_ChannelID_t ChannelID;
    uint8_t Count;
    Protocol_SessionID_t Streamers[8];
  );

  // remote logs: Peer is the other client, the server only relays between two sessions of a channel.
  // C2S and S2C layouts stay identical like the file messages
  __dme(Channel_Log_Request,
    Protocol_ChannelID_t ChannelID;
    Protocol_SessionID_t Peer;
    uint8_t Enable;
  );
  __dme(Channel_Log_Status,
    Protocol_ChannelID_t ChannelID;
    Protocol_SessionID_t Peer;
    uint8_t State; // 0 denied, 1 streaming, 2 stopped
  );
  __dme(Channel_Log_Data,
    Protocol_ChannelID_t ChannelID;
    Protocol_SessionID_t Peer;
    uint64_t Seq;
    uint8_t Stream; // 1 stdout, 2 stderr
    uint16_t Size;
    uint8_t Data[1024];
  );
  __dme(Channel_Voice_Members,
    Protocol_ChannelID_t ChannelID;
    uint8_t Count;
    Protocol_SessionID_t Members[16];
  );
  /* chat, only to sessions that sent Channel_Chat_Probe. Id counts up per channel, a client drops one it has */
  __dme(Channel_Chat_Message,
    Protocol_ChannelID_t ChannelID;
    Protocol_SessionID_t From;
    char Name[32];
    uint32_t Id;
    int64_t Time; /* unix seconds */
    uint16_t Length;
    char Text[Protocol::ChatTextMax];
  );
  /* after the history: the server has chat */
  __dme(Channel_Chat_History_End,
    Protocol_ChannelID_t ChannelID;
  );
  /* who in the voice chat has muted their microphone. Only to sessions that said they know it: bit 4 of Joined in
     Channel_Voice_Join (bit 1 joined, bit 2 muted). A server without it takes any Joined above 0 as joined, so the
     older ones keep working */
  __dme(Channel_Voice_Muted,
    Protocol_ChannelID_t ChannelID;
    uint8_t Count;
    Protocol_SessionID_t Members[16];
  );
  /* a piece of a line From drew on the screen of Source (see ProtocolUDP's Channel_Draw), to those watching that
     screen and to Source itself. Only to sessions that sent a Hello, the answer to which is a Hello too */
  __dme(Channel_Draw,
    Protocol_ChannelID_t ChannelID;
    Protocol_SessionID_t From;
    Protocol_SessionID_t Source;
    uint32_t StrokeID;
    uint32_t Color;
    uint8_t Width;
    uint8_t Flags;
    uint8_t Count;
    uint16_t Points[Protocol::DrawPointsMax * 2];
  );
  /* only to sessions that sent a Profile_Query (see there). Kind and ChannelID, Value as asked; ProfileID 0 is no
     profile. Kind Data is sent to every one of them when profile ProfileID changed to Revision */
  __dme(Profile_Link,
    uint8_t Kind;
    Protocol_ChannelID_t ChannelID;
    uint32_t Value;
    uint32_t ProfileID;
    uint32_t Revision;
  );
  /* a profile, its picture in pieces from Offset 0 like Profile_Set, the bio in every piece */
  __dme(Profile_Data,
    uint32_t ProfileID;
    uint32_t Revision;
    uint32_t Total;
    uint32_t Offset;
    uint16_t Size;
    uint16_t BioLength;
    char Bio[Protocol::ProfileBioMax];
    uint8_t Data[Protocol::ProfileChunkMax];
  );
  /* to the one who made a stream link: whether it is on, and the web address it starts with (empty: this server has
     none). To one who came by a link: Session is whose stream it leads to. Only to sessions that used links */
  __dme(Channel_Link,
    Protocol_ChannelID_t ChannelID;
    uint8_t On;
    Protocol_SessionID_t Session;
    char Address[Protocol::LinkAddressMax];
  );
};

#pragma pack(push, 1)

struct ScreenShare_AudioHeader_t {
  uint16_t Sequence;
};

struct ScreenShare_StreamHeader_Body_t {
  uint8_t sc[3];

  void SetSequence(uint16_t Sequence) {
    *(uint16_t*)&sc[0] ^= *(uint16_t*)&sc[0] & 0xf0ff;
    *(uint16_t*)&sc[0] |= Sequence & 0x00ff | (Sequence & 0x0f00) << 4;
  }
  uint16_t GetSequence() {
    return *(uint16_t*)&sc[0] & 0x00ff | (*(uint16_t*)&sc[0] & 0xf000) >> 4;
  }
  void SetCurrent(uint16_t Current) {
    *(uint16_t*)&sc[1] ^= *(uint16_t*)&sc[1] & 0xff0f;
    *(uint16_t*)&sc[1] |= Current & 0x000f | (Current & 0x0ff0) << 4;
  }
  uint16_t GetCurrent() {
    return *(uint16_t*)&sc[1] & 0x000f | (*(uint16_t*)&sc[1] & 0xff00) >> 4;
  }
};
struct ScreenShare_StreamHeader_Head_t{
  ScreenShare_StreamHeader_Body_t Body;
  uint8_t pf[2];
  #if set_VerboseProtocol_HoldStreamTimes == 1
    struct _VerboseTime_t{
      uint64_t ScreenRead = 0;
      uint64_t SourceOptimize = 0;
      uint64_t Encode = 0;
      uint64_t WriteQueue = 0;
      uint64_t ThreadFrameEnd = 0;
      uint64_t NetworkWrite = 0;
    }_VerboseTime;
  #endif

  void SetPossible(uint16_t Possible){
    *(uint16_t *)&pf[0] ^= *(uint16_t *)&pf[0] & 0xf0ff;
    *(uint16_t *)&pf[0] |= Possible & 0x00ff | (Possible & 0x0f00) << 4;
  }
  uint16_t GetPossible(){
    return *(uint16_t *)&pf[0] & 0x00ff | (*(uint16_t *)&pf[0] & 0xf000) >> 4;
  }
  void SetFlag(uint8_t Flag){
    pf[1] ^= pf[1] & 0x0f;
    *(uint8_t *)&pf[1] |= Flag & 0x0f;
  }
  uint8_t GetFlag(){
    return *(uint8_t *)&pf[1] & 0x0f;
  }
};

#pragma pack(pop)
#pragma pack(pop)

// declared after the packing ends: in the client this file is inside struct ecps_backend_t, and members of it
// declared while the packing is 1 make the class change its packing half way, which a module (ecps_app.ixx) rejects
Protocol_C2S_t Protocol_C2S;
Protocol_S2C_t Protocol_S2C;
