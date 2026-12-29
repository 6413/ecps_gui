#include "test.h"
#include "../client/server_list.h"

using namespace server_list;

TEST("the list of servers") {
  std::vector<server_t> servers;
  check(put(servers, {"", "10.0.0.1", "43254"}), "the server from before the list");
  check(!put(servers, {"again", " 10.0.0.1 ", "043254"}), "the same address is not added twice");
  check(put(servers, {" Home ", "10.0.0.1", "43255"}), "another port is another server");
  check(servers.size() == 2 && servers[1].name == "Home" && servers[0].title() == "10.0.0.1", "names");
  check(!put(servers, {"Home", "10.0.0.1", "43254"}, 1), "nor can one be changed into another");
  check(put(servers, {"Pi", "10.0.0.1", "43255"}, 1) && servers.size() == 2 && servers[1].name == "Pi", "renamed");
  check(find(servers, "10.0.0.1:43255") == 1 && find(servers, "10.0.0.2:43255") == -1, "found by address");
  for (const char* port : {"", "0", "65536", "-1", "80a", "99999999999"}) {
    check(!put(servers, {"", "10.0.0.3", port}), "a wrong port");
  }
  check(!put(servers, {"", "  ", "80"}), "no address");
}
