#include <shared/testing/check.hpp>
#include <trading_system/kill_switch.hpp>

using namespace brindco;

int main() {
  KillSwitch k;
  CHECK(!k.armed());
  k.arm();
  CHECK(k.armed());
  k.disarm();
  CHECK(!k.armed());
  RETURN_TEST_RESULT();
}
