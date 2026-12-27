#pragma once
#include <cstdint>
#include <span>
#include <string_view>

// Which weapon the game has selected, read from what hangs on the Marine's weapon bones
// (docs/WEAPON_AIMING.md, 24 Dec). The bones alone can't say: after a bolter swing Gun_pose sits on
// GUN_L exactly as it does for the pistol, with nothing on it.
namespace vr_weapon {
enum class Item : uint8_t { other,pistol,primary,melee };
// unknown: the slots can't be read, or don't show both guns: judge by the bones instead.
// unsure: both guns are in view and neither is out (the ~70 ms of a swap, a finisher): no change.
enum class Held : uint8_t { unknown,unsure,pistol,primary };
inline const char* name(Held h) {return h==Held::pistol?"pistol":h==Held::primary?"primary":h==Held::unsure?"unsure":"unknown";}
// Object names: replicated_hgun_bolt_pistol_authority_1, ssl_wpn_melee_chainsword_778. In the game's
// weapon classes every "one handed gun" a Marine carries is hgun_* or siege_*_pistol. A gun strike has a
// gun of its own (hgun_*_gun_strike*), shown for the strike whatever is selected.
inline Item item(std::string_view object) {
    const auto has=[&](std::string_view part){return object.find(part)!=std::string_view::npos;};
    if(has("gun_strike")) return Item::other;
    if(has("wpn_melee")) return Item::melee;
    if(has("hgun_") || has("_pistol")) return Item::pistol;
    for(const auto* part:{"arifle_","brifle_","hwpn_","pwpn_","shotgun_","smg_","aux_","siege_"}) if(has(part)) return Item::primary;
    return Item::other;
}
struct Hung {std::string_view bone;Item item{};};
inline Held held(std::span<const Hung> hung) {
    bool pistol{},primary{},pistol_out{},primary_out{},melee_out{};
    for(const auto& h:hung) {
        const bool out=h.bone=="Gun_pose";
        if(h.item==Item::pistol) (out?pistol_out:pistol)=true;
        if(h.item==Item::primary) (out?primary_out:primary)=true;
        if(h.item==Item::melee && h.bone=="GUN_R") melee_out=true;
    }
    if(pistol_out!=primary_out) return pistol_out?Held::pistol:Held::primary;
    if(pistol_out) return Held::unsure;
    if(!pistol || !primary) return Held::unknown;
    // The pistol stays out through a swing; a primary is put away for it and comes back when used.
    return melee_out?Held::primary:Held::unsure;
}
}
