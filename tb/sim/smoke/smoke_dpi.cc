// DPI-C side of the simulator flow check. std::optional confirms that VCS
// compiles DPI sources as C++17.
#include <optional>

namespace {

std::optional<int> increment(int value) {
  return value + 1;
}

}  // namespace

extern "C" int dgc_smoke_increment(int value) {
  return increment(value).value_or(-1);
}
