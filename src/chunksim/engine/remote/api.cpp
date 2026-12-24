#include "remote/api.hpp"

namespace chunksim::api {

std::string map_url(std::string_view map_id) {
  return "https://chunkpicker.firebaseio.com/maps/" + std::string(map_id) + ".json";
}

}  // namespace chunksim::api
