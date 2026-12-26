/* Saving channels.dat and profiles.dat. A change is written a moment later, one write for all that came meanwhile: every
   chat message wrote the chat of every channel to the disk, in the loop that passes the streams on. Stopping the server
   (SIGTERM, SIGINT, closing its window) writes what is waiting first */

void Channel_Write();
void Profile_Write();

enum StateFile_e : uint8_t{
  StateFile_Channels = 1,
  StateFile_Profiles = 2
};
static constexpr uint64_t StateSaveDelay = 1000; /* ms */
static uv_timer_t g_StateTimer;
static uint8_t g_StateChanged = 0;

void State_Flush(){
  uint8_t Changed = g_StateChanged;
  g_StateChanged = 0;
  if(Changed & StateFile_Channels){
    Channel_Write();
  }
  if(Changed & StateFile_Profiles){
    Profile_Write();
  }
}

/* the timer is not moved by further changes, a busy chat would never be saved */
void State_Changed(StateFile_e File){
  g_StateChanged |= File;
  if(!uv_is_active((uv_handle_t *)&g_StateTimer)){
    uv_timer_start(&g_StateTimer, [](uv_timer_t *){ State_Flush(); }, StateSaveDelay, 0);
  }
}

/* takes the old file's place in one step, on Windows too: removing the old one first had a moment without any */
void State_Replace(const std::string& Temporary, const char *File){
  std::error_code ec;
  std::filesystem::rename(Temporary, File, ec);
  if(ec){
    fan::print(std::string("can't replace ") + File + ": " + ec.message());
    std::filesystem::remove(Temporary, ec);
  }
}

/* a file that could not be read whole is kept aside: the next save would write over it */
void State_KeepBroken(const char *File){
  std::error_code ec;
  std::string Kept = std::string(File) + ".broken";
  std::filesystem::copy_file(File, Kept, std::filesystem::copy_options::overwrite_existing, ec);
  fan::print(ec ? std::string("could not keep a copy of ") + File : std::string(File) + " could not be read whole, a copy is in " + Kept);
}

void State_Open(uv_loop_t *Loop){
  uv_timer_init(Loop, &g_StateTimer);
  static uv_signal_t Signals[3];
  int Numbers[] = {SIGTERM, SIGINT, SIGHUP};
  for(int i = 0; i < 3; ++i){
    uv_signal_init(Loop, &Signals[i]);
    uv_signal_start(&Signals[i], [](uv_signal_t *, int){
      State_Flush();
      fan::print("stopped");
      std::fflush(stdout);
      std::_Exit(0);
    }, Numbers[i]);
  }
}