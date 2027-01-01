#pragma once
#include <array>
#include <string>

namespace game {
enum class Strength { Light, Medium, Heavy };
enum class Motion { Dragon, Quarter, Reverse, Half, Knee, Back, Up, Mash, Spin, Triple, Turn };

struct Move {
    int slot;
    const char* key;
    const char* name;
    Motion motion;
    bool kick = false;
    int charge = 0;
    bool rapid() const { return motion == Motion::Mash; }
    bool hasStrength() const { return motion != Motion::Triple && motion != Motion::Turn; }
    Strength defaultStrength() const { return rapid() ? Strength::Medium : Strength::Heavy; }
};

struct MoveList {
    const char* key;
    Move moves[4];
    const Move* find(int slot) const {
        for (const auto& move : moves)
            if (move.key && move.slot == slot) return &move;
        return nullptr;
    }
    std::string setting(const Move& move) const {
        return std::string("move.") + key + "." + move.key;
    }
};

// Charge times include three frames beyond the measured minimum.
inline constexpr MoveList moveTable[] = {
    {"ryu", {{0,"shoryuken","昇龍",Motion::Dragon}, {1,"hadoken","波動",Motion::Quarter},
             {2,"tatsumaki","旋風",Motion::Reverse,true}}},
    {"honda", {{0,"headbutt","頭槌",Motion::Back,false,63}, {1,"hands","百裂",Motion::Mash}}},
    {"blanka", {{0,"roll","滾球",Motion::Back,false,63}, {1,"electricity","電擊",Motion::Mash}}},
    {"guile", {{0,"sonic_boom","音速",Motion::Back,false,63}, {2,"flash_kick","倒踢",Motion::Up,true,63}}},
    {"ken", {{0,"shoryuken","昇龍",Motion::Dragon}, {1,"hadoken","波動",Motion::Quarter},
             {2,"tatsumaki","旋風",Motion::Reverse,true}}},
    {"chunli", {{2,"lightning","百裂",Motion::Mash,true}, {3,"spinning","迴旋",Motion::Up,true,63}}},
    {"zangief", {{0,"piledriver","打樁",Motion::Spin}, {1,"lariat","迴旋",Motion::Triple}}},
    {"dhalsim", {{0,"fire","火球",Motion::Quarter}, {1,"flame","噴火",Motion::Half}}},
    {"bison", {{0,"crusher","衝撞",Motion::Back,false,63}, {2,"scissors","剪刀",Motion::Back,true,96},
               {3,"head_press","踩頭",Motion::Up,true,63}}},
    {"sagat", {{0,"tiger_uppercut","昇龍",Motion::Dragon}, {1,"high_shot","上波",Motion::Quarter},
               {2,"tiger_knee","虎膝",Motion::Knee,true}, {3,"low_shot","下波",Motion::Quarter,true}}},
    {"balrog", {{0,"dash_punch","衝拳",Motion::Back,false,43}, {1,"turn_punch","轉身",Motion::Turn},
                {2,"dash_upper","勾拳",Motion::Back,true,43}}},
    {"vega", {{0,"rolling","滾動",Motion::Back,false,63}, {2,"flying","飛身",Motion::Up,true,63}}}
};

inline const MoveList* movesFor(int character) {
    return character >= 0 && character < int(std::size(moveTable)) ? &moveTable[character] : nullptr;
}

struct MoveStrengths {
    std::array<std::array<Strength, 4>, std::size(moveTable)> values{};
    MoveStrengths() {
        for (size_t id = 0; id < values.size(); ++id)
            for (const auto& move : moveTable[id].moves)
                if (move.key) values[id][move.slot] = move.defaultStrength();
    }
};
}
