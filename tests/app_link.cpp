#include "test.h"
#include <charconv>
#include <string_view>
#include "../client/app_link.h"

TEST("link from the page to the app") {
  app_link::link_t link {"91-152-10-247.sslip.io:43254", "p\xc3\xa4\xc3\xa4 & #1 = 100% \"x\"", "00112233445566778899aabbccddeeff"};
  auto back = app_link::parse(app_link::make(link));
  check(back && back->server == link.server && back->channel == link.channel && back->key == link.key, "comes back as it was made");
  std::string text = app_link::make(link);
  check(text.find(' ') == std::string::npos && text.find('"') == std::string::npos, "nothing in it a command line would split at");
  check(app_link::parse("ecps://share/?channel=tarkov") && app_link::parse("ecps://share/?channel=tarkov")->server.empty(), "with the browser's / and without a server");
  for (const char* wrong : {"", "ecps:", "ecps://share", "ecps://share?", "ecps://share?server=a:1", "ecps://run?channel=x", "https://share?channel=x",
    "ecps://share?channel=%", "ecps://share?channel=%4", "ecps://share?channel=a%0Ab", "ecps://share?channel=x&server=a", "ecps://share?channel=x&server=:1",
    "ecps://share?channel=x&server=a:0", "ecps://share?channel=x&server=a:65536", "ecps://share?channel=x&server=a%20b:1", "ecps://share?channel=x&server=a:1x",
    "ecps://share?channel=x#s=", "ecps://share?channel=x#s=zz", "ecps://share?channel=x#other"}) {
    check(!app_link::parse(wrong), wrong);
  }
  check(!app_link::parse("ecps://share?channel=" + std::string(3000, 'a')), "too long");
  std::mt19937 random(1);
  for (int i = 0; i < 20000; ++i) {
    std::string broken = text;
    for (int n = random() % 4 + 1; n--;) {
      broken[random() % broken.size()] = (char)random();
    }
    broken.resize(random() % (broken.size() + 1));
    app_link::parse(broken);
  }
  check(true, "broken ones do no harm");
}
