#pragma once
#include <map>
#include <set>
#include <cstdint>
#include <string>

void parseMoveFrames(std::map<int, int>& frames, const std::string& value);
void parseShoryukenFrames(std::set<int>& frames, const std::string& value);
int positive(const std::string& text);
std::map<int, uint32_t> inputScript(const std::string& path);
