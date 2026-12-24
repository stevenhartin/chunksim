// The calculator itself as `engine.osrs_dps`, for the tests that hand one of its
// monsters to `costing/dps_bridge` or check a scaling against it.
#include "reflect.hpp"

#ifdef CHUNKSIM_DPS
namespace {
constexpr const char* stem_osrs_dps = std::define_static_string("osrs_dps");
void fill_osrs_dps(reflected::Module& into) { reflected::walk<^^osrs_dps, ^^stem_osrs_dps, true>(into); }
const reflected::Register registered_osrs_dps{"osrs_dps", &fill_osrs_dps};
}  // namespace
#endif
