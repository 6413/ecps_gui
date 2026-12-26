#include "../prot.h"

// filler
static fan::event::task_t default_s2c_cb(ecps_backend_t& backend, const tcp::ProtocolBasePacket_t& base) {
  __abort();
  return {};
}

void _print(uint32_t fd, const char *format, ...){
  IO_fd_t fd_stdout;
  IO_fd_set(&fd_stdout, fd);
  va_list argv;
  va_start(argv, format);
  IO_vprint(&fd_stdout, format, argv);
  va_end(argv);
}
#define WriteInformation(...) _print(FD_OUT, __VA_ARGS__)
#define WriteError(...) _print(FD_ERR, __VA_ARGS__)

bool TCP_Seal(NET_TCP_peer_t *peer, const void *Data, uintptr_t Size, std::vector<char> &Out);

/* Messages that may wait for one client. One that never reads (or a line that is dead) made them pile up until the server
   had no memory left: each write also starts its timeout again. A whole channel, its chat and pictures are far under this */
static constexpr uintptr_t TCP_WaitingMax = 8192;

void TCP_write_DynamicPointer(NET_TCP_peer_t *peer, void *Data, uintptr_t Size){
  uintptr_t Waiting = VAS_usage(&peer->queue);
  if(Waiting >= TCP_WaitingMax){
    /* not closed here, whoever writes may be going through a list this client is in: the loop sees the end of the
       connection and closes it from there */
    if(Waiting == TCP_WaitingMax){
      fan::print("a client does not read what it is sent, closing its connection");
    }
    NET_socket_t Socket = NET_TCP_gsfp(peer);
    NET_shutdown(&Socket);
    return;
  }
  std::vector<char> Sealed;
  if(TCP_Seal(peer, Data, Size, Sealed)){
    Data = Sealed.data();
    Size = Sealed.size();
  }
  NET_TCP_Queue_t Queue;
  Queue.DynamicPointer.ptr = Data;
  Queue.DynamicPointer.size = Size;
  NET_TCP_write_loop(
    peer,
    NET_TCP_GetWriteQueuerReferenceFirst(peer),
    NET_TCP_QueueType_DynamicPointer,
    &Queue);
}
