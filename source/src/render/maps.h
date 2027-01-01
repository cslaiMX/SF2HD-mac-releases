#pragma once
#include "light.h"
#include "sf2hd_json.h"
#include <set>

namespace render {
using Json = sf2hd::json::value;
const Json& field(const Json&, const char* key);
std::string readFile(const std::string& path);
Json parseJson(const std::string& bytes, const std::string& path);
std::vector<std::string> paths(const std::string& list);
void loadMaps(const std::string& root, const Settings&, const std::string& pack,
              const Json&, unsigned characters, const std::set<std::string>& skip, sf2hd::light_config&);
}
