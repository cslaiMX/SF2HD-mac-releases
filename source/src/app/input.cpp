#include "input.h"
#include "engine.h"
#include <charconv>
#include <fstream>
#include <sstream>
#include <stdexcept>

int positive(const std::string& text) {
    int value = 0;
    auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, value);
    if (result.ptr != end || result.ec != std::errc{} || value <= 0)
        throw std::runtime_error("Expected a positive frame number: " + text);
    return value;
}

void parseMoveFrames(std::map<int, int>& frames, const std::string& value) {
    if (value.empty() || value.back() == ',')
        throw std::runtime_error("Expected --move-at <frame:slot[,frame:slot...]>");
    std::istringstream list(value);
    for (std::string entry; std::getline(list, entry, ',');) {
        auto colon = entry.find(':');
        if (colon == std::string::npos || colon + 2 != entry.size() ||
            entry.back() < '0' || entry.back() > '3')
            throw std::runtime_error("Invalid --move-at entry: " + entry);
        if (!frames.emplace(positive(entry.substr(0, colon)), entry.back() - '0').second)
            throw std::runtime_error("Duplicate --move-at frame: " + entry);
    }
}

void parseShoryukenFrames(std::set<int>& frames, const std::string& value) {
    if (value.empty() || value.back() == ',')
        throw std::runtime_error("Expected --shoryuken-at <frame[,frame...]>");
    std::istringstream list(value);
    for (std::string number; std::getline(list, number, ',');)
        if (!frames.insert(positive(number)).second)
            throw std::runtime_error("Duplicate --shoryuken-at frame: " + number);
}

std::map<int, uint32_t> inputScript(const std::string& path) {
    std::map<int, uint32_t> inputs;
    std::ifstream file(path);
    if (!file) throw std::runtime_error("Cannot open input script: " + path);
    const std::string names[] = {"coin", "start", "up", "down", "left", "right", "lp", "mp", "hp", "lk", "mk", "hk"};
    uint32_t mask = 0;
    int previous = 0, lineNumber = 0;
    for (std::string line; std::getline(file, line);) {
        ++lineNumber;
        std::istringstream words(line.substr(0, line.find('#')));
        std::string index, key, action, extra;
        if (!(words >> index)) continue;
        int frame = positive(index);
        if (!(words >> key >> action) || words >> extra || frame < previous ||
            (action != "down" && action != "up") || key.size() < 4 ||
            (key.substr(0, 3) != "p1." && key.substr(0, 3) != "p2."))
            throw std::runtime_error("Invalid input line " + std::to_string(lineNumber));
        int button = 0;
        while (button < game::buttons && names[button] != key.substr(3)) ++button;
        if (button == game::buttons) throw std::runtime_error("Unknown key: " + key);
        uint32_t bit = 1u << (button + (key[1] == '2' ? game::buttons : 0));
        if (action == "down") mask |= bit;
        else mask &= ~bit;
        inputs[frame] = mask;
        previous = frame;
    }
    return inputs;
}

