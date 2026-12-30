// ViceMenu: the cheat menu bundled with ViceHook.
//
// F4 opens it. Numpad 8/2 or the arrows move, 4/6 or Left/Right change a value,
// 5 or Enter selects, 0 or Backspace goes back; while it is open those keys
// don't reach the game. The Keys page (or ViceMenu.ini's [keys]) changes them,
// and gives any toggle or action a hotkey that works while the menu is closed.
// On a pad, d-pad down + Y opens it; the d-pad moves and changes values, A
// selects, B goes back, and those buttons don't reach the game while it is open.
// Toggles are re-applied while on, because the game's own scripts set the same
// state back. Settings, positions, keys, hotkeys, favourites and the garage are
// kept in ViceMenu.ini beside ViceMenu.so, in ViceHook's plugins/ folder.
//
// Linux: ViceMenu.so links against libViceHook.so, which has every export of the SDK. One that does nothing on Linux yet
// (a stub) counts as missing wherever ViceMenu looks an export up (menuProc), so its rows and pages stay away as they do
// under an older ViceHook on Windows.
#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iterator>
#include <deque>
#include <map>
#include <memory>
#include <sstream>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include <vicehook/natives.h>
#include "../data/landmarks.h"
#include "../data/placelist.h"
#include "../data/interiornames.h"
#include "../data/interiorlabels.h"
#include "../model/savespage.h"
#include "../data/weatherlist.h"
#include "../data/scenariolist.h"
#include "../data/cliplist.h"
#include "lua/host.h"
#include "game/hookgame.h"
#include "../model/modlist.h"
#include "../model/modfiles.h"
#include "nearcar.h"
#include "../model/zipread.h"
#include "../data/perflist.h"
#include "../model/places.h"
#include "../model/loadouts.h"
#include "common/hash64.h"
#include "../model/profiles.h"
#include "common/settings.h"
#include "common/wholefile.h"
#include "../model/preview.h"
#include "game/spawnlist.h"
#include "game/storylist.h"
#include "../model/help.h"
#include "theme.h"
#include "vh_builtins.h"
#include "vh_langs.h"
#include "game/weaponlist.h"
#include "common/platform.h"
#include "common/redact.h"
#include "plugins/folder.h"
#include "../system/clipboard.h"
#include "../system/files.h"
#include "../system/folders.h"
#include "../system/keyboard.h"
#include "../system/process.h"
#include "../system/runstate.h"
#include "../system/sha256.h"
#include "../system/workers.h"

namespace {

// ---------------------------------------------------------------------------
// Languages: English, and each language file: lang/*.txt, built in (vh_langs.h), and ViceMenu-lang/*.txt beside
// ViceMenu.so, read at start (a file there adds a language, or replaces a built-in one with its code). Keyed by the
// English text; a missing entry stays English. Log lines and the self-test stay English, so logs stay searchable.
// ---------------------------------------------------------------------------
std::vector<vm::Language> g_langs;
int g_langChoice;               // 0 auto (the desktop's language), 1 English, then g_langs[choice - 2]
const vm::Language* g_lang;     // the language in use; null for English

const char* tr(const char* en) {
    if (!g_lang) return en;
    auto it = g_lang->text.find(en);
    return it == g_lang->text.end() ? en : it->second.c_str();
}

// printf with a translated format: one whole sentence per message, so word order can change with the language.
std::string trf(const char* fmt, ...) {
    char b[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof(b), tr(fmt), a);
    va_end(a);
    return b;
}

/**
 *
 * the desktop's language as a code such as de-DE, as LANGUAGE, LC_ALL, LC_MESSAGES or LANG names it (the first set,
 * in that order; LANGUAGE may list several, the first counts)
 *
 * @returns {std::string} the code, "" for none or C and POSIX
 */
std::string desktopLanguage() {
    for (const char* var : {"LANGUAGE", "LC_ALL", "LC_MESSAGES", "LANG"}) {
        const char* v = getenv(var);
        if (!v || !*v) continue;
        std::string code = v;
        code = code.substr(0, code.find(':'));  // LANGUAGE: a list
        code = code.substr(0, code.find('.'));  // de_DE.UTF-8
        const size_t at = code.find('@');       // sr_RS@latin
        const std::string variant = at == std::string::npos ? "" : code.substr(at + 1);
        code = code.substr(0, at);
        if (code.empty() || code == "C" || code == "POSIX") continue;
        std::replace(code.begin(), code.end(), '_', '-');
        return variant == "Hant" ? code + "-Hant" : code;
    }
    return "";
}

// Automatic: the language whose code is the desktop's language (de-DE), else its first part (de); Chinese in
// Taiwan, Hong Kong and Macau is zh-TW.
void pickLanguage() {
    g_lang = nullptr;
    if (g_langChoice >= 2) {
        if (g_langChoice - 2 < static_cast<int>(g_langs.size())) g_lang = &g_langs[g_langChoice - 2];
        return;
    }
    if (g_langChoice != 0) return;
    std::string want = desktopLanguage();
    if (want.empty()) return;
    const std::string primary = want.substr(0, want.find('-'));
    if (primary == "zh")
        want = want.find("TW") != std::string::npos || want.find("HK") != std::string::npos ||
                       want.find("MO") != std::string::npos || want.find("Hant") != std::string::npos
                   ? "zh-TW"
                   : "zh-CN";
    for (auto& l : g_langs)
        if (strcasecmp(l.code.c_str(), want.c_str()) == 0) return void(g_lang = &l);
    for (auto& l : g_langs)
        if (strcasecmp(l.code.substr(0, l.code.find('-')).c_str(), primary.c_str()) == 0) return void(g_lang = &l);
}

// ---------------------------------------------------------------------------
// Optional exports: those of a newer ViceHook on Windows, looked up by name. On Linux a stub counts as missing
// ---------------------------------------------------------------------------
/**
 *
 * an export of the ViceHook this plugin bound to, when it does something here
 *
 * @param name the export's name
 *
 * @returns {F*} the export, null when it is missing or a stub of ViceHook for Linux (getHookFeature says 0)
 */
template <class F>
F* menuProc(const char* name) {
    return getHookFeature(name) == 0 ? nullptr : hookProc<F>(name);
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
uint32_t joaat(const char* s) {
    uint32_t h = 0;
    for (; *s; s++) {
        h += static_cast<uint8_t>(tolower(static_cast<uint8_t>(*s)));
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

Vector3 vec(float x, float y, float z) { return Vector3{x, y, z, 0}; }

// Shown in the menu's language, logged in English.
void notifyText(const std::string& shown, const std::string& logged) {
    showNotification(shown.c_str());
    logLine(("ViceMenu: " + logged).c_str());
}
void notify(const char* en) { notifyText(tr(en), en); }
void notifyf(const char* fmt, ...) {
    char en[512], shown[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(en, sizeof(en), fmt, a);
    va_end(a);
    va_start(a, fmt);
    vsnprintf(shown, sizeof(shown), tr(fmt), a);
    va_end(a);
    notifyText(shown, en);
}

Ped me() { return PLAYER::PLAYER_PED_ID(); }

Vehicle myVehicle() { return PED::GET_VEHICLE_PED_IS_USING(me(), FALSE); }

// What moves when the player moves: the vehicle when driving.
Entity mover() {
    Vehicle v = myVehicle();
    return v.valid() ? v : me();
}

uint64_t g_watchUntil;  // a teleport's landing is watched until then (watchLanding), 0 when it isn't

// A teleport that left E where it was is tried once more, unfrozen (an M29 run, 2026-12-17: after one interior every
// teleport left the player in place), and the log says so.
void teleport(Entity e, Vector3 p) {
    if (e == mover()) g_watchUntil = 0;  // the menu moves the player itself: that is no fall
    ENTITY::SET_ENTITY_COORDS(e, p, FALSE, FALSE, FALSE, FALSE, -1.0f);
    const Vector3 at = ENTITY::GET_ENTITY_COORDS(e, FALSE);
    if ((at.x - p.x) * (at.x - p.x) + (at.y - p.y) * (at.y - p.y) < 25.f) return;
    const bool frozen = ENTITY::_IS_ENTITY_FROZEN(e) != FALSE;
    ENTITY::FREEZE_ENTITY_POSITION(e, FALSE);
    ENTITY::SET_ENTITY_COORDS(e, p, FALSE, FALSE, FALSE, FALSE, -1.0f);
    const Vector3 again = ENTITY::GET_ENTITY_COORDS(e, FALSE);
    char l[400];
    snprintf(l, sizeof(l), "ViceMenu: a teleport to %.0f %.0f left it at %.0f %.0f (frozen %d); unfrozen and tried again: at %.0f %.0f",
             p.x, p.y, at.x, at.y, frozen, again.x, again.y);
    logLine(l);
    if ((again.x - p.x) * (again.x - p.x) + (again.y - p.y) * (again.y - p.y) < 25.f) return;
    // Still held (M29 runs, 2026-12-17: after one interior every teleport left the player at -458 -877, not frozen). What
    // the game says about the player, then whatever could hold it let go, and once more without the offset.
    const Ped self = me();
    snprintf(l, sizeof(l), "ViceMenu: held at %.0f %.0f: attached %d, ragdoll %d, dead %d, in a vehicle %d, interior %d, load scene %d, "
             "switch %d, faded out %d, in water %d",
             again.x, again.y, ENTITY::IS_ENTITY_ATTACHED(e), PED::IS_PED_RAGDOLL(self), ENTITY::IS_ENTITY_DEAD(self),
             PED::IS_PED_IN_ANY_VEHICLE(self, FALSE, FALSE, FALSE), INTERIOR::GET_INTERIOR_FROM_ENTITY(e),
             STREAMING::IS_LOAD_SCENE_ACTIVE(), STREAMING::IS_PLAYER_SWITCH_IN_PROGRESS(), CAM::IS_SCREEN_FADED_OUT(),
             ENTITY::IS_ENTITY_IN_WATER(e));
    logLine(l);
    TASK::CLEAR_PED_TASKS_IMMEDIATELY(self, FALSE, FALSE);
    if (ENTITY::IS_ENTITY_ATTACHED(e)) ENTITY::DETACH_ENTITY(e, TRUE, TRUE);
    STREAMING::NEW_LOAD_SCENE_STOP();
    STREAMING::CLEAR_FOCUS();
    INTERIOR::CLEAR_ROOM_FOR_ENTITY(e);
    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(e, p, FALSE, FALSE, FALSE, 0.f);
    const Vector3 freed = ENTITY::GET_ENTITY_COORDS(e, FALSE);
    snprintf(l, sizeof(l), "ViceMenu: let go (tasks cleared, detached, load scene stopped, focus and room cleared), then: at %.0f %.0f",
             freed.x, freed.y);
    logLine(l);
}

namespace water { bool calmWater(Vector3 at, float* h); }
// The ground under AT. The native writes the height on every return it makes; when it faults (ViceHook catches it) the
// height stays NaN, and FAULTED says so. Three faults in a row and ViceHook stops calling it for the session, so the
// callers stop at two (2026-12-16: it faulted in game at a county's point although collision read as loaded).
bool groundZ(Vector3 at, float* z, bool* faulted = nullptr) {
    // 16-byte aligned: the game writes through these with aligned stores, and a 4-byte aligned buffer faulted in some
    // builds and not others, as the stack layout moved (2026-12-16)
    alignas(16) float normal[4] = {};
    alignas(16) float found = std::numeric_limits<float>::quiet_NaN();
    at.z = 1000.f;
    // The native writes through plain pointers (float*, vector*).
    const bool ok = MISC::GET_GROUND_Z_AND_NORMAL_FOR_3D_COORD(at, reinterpret_cast<Any>(&found), reinterpret_cast<Any>(normal)) != FALSE;
    if (faulted) *faulted = !ok && std::isnan(found);
    if (!ok) return false;
    *z = found;
    return true;
}

// held now, with the game's window in front (ViceHook knows: its input comes from PengVIn)
bool keyDown(int vk) { return keyIsDown(vk) != FALSE; }

// ---------------------------------------------------------------------------
// State of the features
// ---------------------------------------------------------------------------
struct {
    bool god, neverWanted, policeIgnore, everyoneIgnore, noRagdoll, invisible, stamina, fastRun, freeze;
    int runRate = 2;  // index into kRates
    bool infAmmo;
    bool vehGod, vehAutoRepair, seatbelt, vehInvisible;
    bool noclip;
    int weather;
    bool holdWeather;
    bool thermalVision, nightVision;
    int traffic = 4, peds = 4;  // index into kDensity; 4 = 1.0 (normal)
    bool noCops, noTrains, noBoats;
    bool showCoords, showSpeed;
    bool saveWarning = true;  // M30: the notice when a save starts with mods on (Misc)
    int accent = 0, layout = 0;  // Misc: the accent preset and the layout (theme.h); ViceMenu.theme wins over both
    int savedWanted = -1;
    int wanted;  // choice for "Set wanted level"
    bool superJump, explosiveAmmo, oneShot;
    bool focus;  // M15: unlimited focus
    int regen;   // M15: health regeneration, an index into kRegen
    bool walkOnWater;
    int power;   // index into kPower; 0 = normal
    bool fly, autoDrive;  // M17: the vehicle flies where the camera points; the game drives it
    int gunMode;          // M16: what a shot does to what the player aims at, an index into kGunModes
    bool fleePeds;
    int gravity; // index into kGravity
    bool enterSpawned = true;
    int look[std::size(kLooks)];  // option per looks slot
} S;

const float kRates[] = {1.25f, 1.5f, 2.0f, 2.5f, 3.0f};
const float kDensity[] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 1.5f, 2.0f};
const float kPower[] = {1.0f, 2.0f, 5.0f, 10.0f, 25.0f, 50.0f};
const char* kGravity[] = {"Normal", "Low", "Very low", "Moon"};
const float kGravityStrength[] = {9.8f, 6.0f, 3.0f, 1.6f};  // m/s2
const float kRain[] = {0.0f, 0.25f, 0.5f, 1.0f};
const float kWind[] = {0.0f, 3.0f, 8.0f, 12.0f};
const float kWaves[] = {0.0f, 0.5f, 1.0f, 2.0f, 3.0f};
int g_rain, g_wind, g_waves = 2;
const char* kWeathers[] = {"sunny", "am_clear", "highpressure", "am_mixed", "fog", "am_fog", "am_heavyrain",
                           "am_thunder_storm", "am_thunder_lightning_au", "am_tropical_storm", "hurricane"};
const char* kWeatherNames[] = {"Sunny", "Clear", "High pressure", "Mixed", "Fog", "Heavy fog", "Heavy rain",
                               "Thunderstorm", "Lightning", "Tropical storm", "Hurricane"};

std::vector<vm::Loadout> g_loadouts;  // Weapons > Loadouts: [loadouts] in ViceMenu.ini, in the order saved
std::vector<vm::Place> g_places;  // saved positions: [teleports] in ViceMenu.ini, in the order saved

// Props spawned through ViceMenu (Spawn or a loaded set), for the prop editor; g_sel is the one being edited.
struct LiveProp { Entity e; uint64_t key; const char* name; };
std::vector<LiveProp> g_props;
int g_sel = -1;
int g_moveStep = 2, g_turnStep = 2;  // index into kMoveSteps, kTurnSteps
const float kMoveSteps[] = {0.05f, 0.25f, 1.0f, 5.0f};
const float kTurnSteps[] = {1.0f, 5.0f, 15.0f, 45.0f};  // degrees on screen and in set files
// The rotation natives take and give radians (in game 2026-12-11: 45 set read back 1.02, 45 rad wrapped).
constexpr float kRad = 3.14159265f / 180.f;
int g_perf[std::size(kPerf)];  // the option shown per performance slot (not kept; the page doesn't read the vehicle's own)

// Spawn favourites and the last spawned (model keys), and the garage: vehicles with the looks set on them here.
std::vector<uint64_t> g_favs, g_recent;
std::vector<std::string> g_favItems;  // favourite options, by their English names (the ids hotkeys use)
bool g_dirtyPages;  // search, favourites, recent, garage: built again at the next input pass
constexpr size_t kMaxFavs = 100, kMaxRecent = 20, kMaxGarage = 200, kMaxFavItems = 50, kMaxLooks = 200;
constexpr int kLookSlots = static_cast<int>(std::size(kLooks));
struct GarageCar {
    uint64_t key;
    int look[kLookSlots];          // option per slot, -1 = not set here
    std::vector<uint32_t> parts;   // every part it had (getVehicleParts), put back with addVehiclePart
};
std::vector<GarageCar> g_garage;
std::vector<uint64_t> g_savedLooks;  // Change model's saved looks: ped model keys, newest first
Vehicle g_lookVeh;            // the vehicle the looks below were set on
int g_lookSet[kLookSlots];    // option set through Looks on g_lookVeh, -1 = none
int g_perfSet[std::size(kPerf)];  // the same for performance parts (Lua mods read both: vh.vehicle_parts)

bool g_checkUpdates;     // off unless the user says yes: then one request to GitHub per launch (README: "Update check")
int g_updateAnswer = -1;  // -1 not asked yet (the menu asks once), 0 no, 1 yes
void syncUpdateAnswer();  // B34: the answer is ViceHook's (updatesState); below
void setUpdateAnswer(bool yes);
void buildUpdates();

// Keys: two keyboard keys per menu key, and hotkeys, from [keys] and [hotkeys] (settings.h); the pad's are fixed.
using namespace vm;
using Key = int;
Bindings g_bind;

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------
void heal() {
    Ped p = me();
    ENTITY::SET_ENTITY_HEALTH(p, ENTITY::GET_ENTITY_MAX_HEALTH(p, FALSE), Entity{}, FALSE, FALSE);
    for (int i = 0; i < 6; i++) {  // the six per-ped vitals {current, max}
        float max = PED::VI_GET_PED_VITAL_MAX(p, i);
        if (max > 0) PED::VI_SET_PED_VITAL(p, max, i);
    }
}

void clearWanted() {
    PLAYER::CLEAR_PLAYER_WANTED_LEVEL(me());
}

void setWanted(int level) {
    clearWanted();
    if (level > 0) PLAYER::VI_RAISE_PLAYER_WANTED_LEVEL(me(), level);
}

// A push up (and forward): no velocity getter exists, so the direction comes from the heading.
void launch(Entity e, float forward, float up) {
    Vector3 f = ENTITY::GET_ENTITY_FORWARD_VECTOR(e);
    ENTITY::SET_ENTITY_VELOCITY(e, vec(f.x * forward, f.y * forward, up));
}

void enterNearestVehicle() {
    Vector3 p = ENTITY::GET_ENTITY_COORDS(me(), FALSE);
    Vehicle v = nearestVehicle(p, 50.f, vehicleSeatOpen);
    if (!v.valid()) return notify("No vehicle within 50 m");
    PED::SET_PED_INTO_VEHICLE(me(), v, -1);
}

Ped otherCharacter() { return PLAYER::VI_GET_SECONDARY_PLAYER_PED(); }

void bringOtherCharacter() {
    Ped o = otherCharacter();
    if (!o.valid()) return notify("The other character is not available");
    teleport(o, ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(me(), vec(0, 2.5f, 0)));
    notify("Brought the other character");
}

// Switch to the other lead, as the game's own lead switch does (CHANGE_PLAYER_PED, switchTo below).
bool switchTo(Ped p);
Ped g_ownPedFwd();
bool switchCharacter() {
    Ped o = otherCharacter();
    if (!o.valid() || !ENTITY::DOES_ENTITY_EXIST(o)) return notify("The other character is not available"), false;
    if (myVehicle().valid()) return notify("Get out of the vehicle first"), false;
    if (g_ownPedFwd().valid()) return notify("Go back to your own character first"), false;
    Vector3 at = ENTITY::GET_ENTITY_COORDS(o, FALSE);
    if (at.z < -100.f || at.z > 3000.f) teleport(o, ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(me(), vec(0, 2.5f, 0)));
    if (!switchTo(o)) return notify("The game would not switch you"), false;
    notify("You are the other character now");
    return true;
}

void goToOtherCharacter() {
    Ped o = otherCharacter();
    if (!o.valid()) return notify("The other character is not available");
    Vector3 p = ENTITY::GET_ENTITY_COORDS(o, FALSE);
    if (p.z < -100.f || p.z > 3000.f) return notify("The other character is parked off the map");
    teleport(mover(), ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(o, vec(0, -2.5f, 0)));
}

void vehicleDoors(bool open) {
    Vehicle v = myVehicle();
    if (!v.valid()) return notify("Not in a vehicle");
    if (!open) return VEHICLE::SET_VEHICLE_DOORS_SHUT(v, FALSE);
    for (int d = 0; d < 6; d++) VEHICLE::SET_VEHICLE_DOOR_OPEN(v, d, FALSE, FALSE);
}

void fixTyres() {
    Vehicle v = myVehicle();
    if (!v.valid()) return notify("Not in a vehicle");
    for (int t = 0; t < 8; t++) VEHICLE::SET_VEHICLE_TYRE_FIXED(v, t);
}

void repairVehicle() {
    Vehicle v = myVehicle();
    if (!v.valid()) return notify("Not in a vehicle");
    VEHICLE::SET_VEHICLE_FIXED(v);
    VEHICLE::SET_VEHICLE_ENGINE_HEALTH(v, 1000.f);
    VEHICLE::SET_VEHICLE_BODY_HEALTH(v, 1000.f);
    VEHICLE::SET_VEHICLE_PETROL_TANK_HEALTH(v, 1000.f);
    VEHICLE::SET_VEHICLE_DIRT_LEVEL(v, 0.f);
}

void flipVehicle() {
    Vehicle v = myVehicle();
    if (!v.valid()) return notify("Not in a vehicle");
    Vector3 r = ENTITY::GET_ENTITY_ROTATION(v, 2);
    ENTITY::SET_ENTITY_ROTATION(v, vec(0, 0, r.z), 2, TRUE);
}

void boost(float add) {
    Vehicle v = myVehicle();
    if (!v.valid()) return notify("Not in a vehicle");
    float speed = add == 0 ? 0 : ENTITY::GET_ENTITY_SPEED(v) + add;
    VEHICLE::SET_VEHICLE_FORWARD_SPEED(v, speed, FALSE);
}

void step(float fwd, float up) {
    Entity e = mover();
    Vector3 p = ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(e, vec(0, fwd, up));
    teleport(e, p);
}

// Teleport to the map waypoint: wait above it, then lower onto the ground once its collision has streamed in.
// The game streams collision around the player: held at 800 m it never loaded (VIctory, 2026-12-10), held at 150 m
// it loaded in about 3 s. Under larp the ground native faults while it isn't loaded (issue #9), so it is only asked
// once HAS_COLLISION_LOADED_AROUND_ENTITY says so (in game it answered false, then true, exactly as the ground native).
struct {
    int phase;  // 0 idle, 3 not begun: waits for the game's scene, 1 waiting for ground, 2 placed, held until the ground there is steady
    bool landed;  // the last one found the ground
    const char* label;  // a landmark's name, or nullptr for the waypoint
    Vector3 dest;
    uint64_t until;
    uint64_t loadedAt;  // when collision first read as loaded around the player, 0 while it doesn't
    int faults;          // ground probes of this teleport that faulted
    Vector3 from;        // where the player was before it
    Vector3 at;          // phase 2: where the player was put, and since when
    uint64_t since;
    bool back;                 // phase 2: put back at FROM, as the ground never loaded
    std::vector<Entity> held;  // phase 2: all it froze (the car too, when the player gets out of it meanwhile)
    float ground;              // phase 2: the ground's height under the player, NaN before it is read
    bool again;                // phase 2: the watch holds them once more, maybe under a bridge or a roof by now
    float street;              // the ground's height at the first let-go, NaN when it wasn't read: no bridge or roof
    uint64_t steadyAt;        // phase 2: since when it is loaded with the ground at that height, 0 while it isn't
    uint64_t look;            // phase 2: the next log line; after it, the next look at the landing
    std::vector<Entity> watched;  // after phase 2: what it let go
    DWORD wait;                // phase 1: how long it looks for the ground
    uint64_t sceneMax;        // phase 3: from then on it goes during a scene of the game too
    uint64_t say;             // phase 3: the next notice, so the wait never looks stuck
    int aside;                 // is the spot inside a thing: 0 not asked yet, from 1 the next spot beside it to try, -1 it wasn't
                               // at the let-go (the watch asks on), -2 done
    Entity thing;              // what the spot is inside
    std::string tried;         // why each spot beside it was no good: g ground, w water, r room, b something between
    uint64_t thingLook;       // the watch's next look for a thing
} g_tp;

// How long the ground must stay loaded and at one height before the player is let go, and how long the landing is
// watched after that. "Loaded" alone isn't enough: in a game run it was yes right after the hop, no 2.6 s later, then
// yes again while the car sank (2026-12-22).
constexpr uint64_t kSteadyMs = 2000, kWatchMs = 10000;

// The game plays a scene of its own after a save loads, 8 to 25 s long, and near its end it puts the player on the
// save's spot: a trip that landed before that was undone (2026-12-22). So a trip asked for during a scene, or up to
// kAfterSceneMs after it, waits where the player is, kSceneMaxMs at most. The scene came 1.7 to 3.4 s after the start,
// so for the first kSceneComesMs a trip waits for it to come too.
constexpr uint64_t kSceneComesMs = 5000, kAfterSceneMs = 3000, kSceneMaxMs = 35000;
bool sceneHolds() {
    static uint64_t first = 0, seen = 0;  // the first time with a player, the last time in a scene; 0 for never
    const uint64_t now = vl::ticks();
    if (!first && me().valid()) first = now;
    if (AUDIO::_0x5729033625EDA6F2()) seen = now;
    return seen ? now - seen < kAfterSceneMs : now - first < kSceneComesMs;
}

float holdZ(Vector3 d) { return std::max(150.f, d.z + 50.f); }  // above most ground; inside a hill is fine, held

// Where the player was before each teleport of the menu's own (Teleport > Places > Back to where I was), newest last.
std::vector<Vector3> g_undo;
void rememberSpot() {
    g_undo.push_back(ENTITY::GET_ENTITY_COORDS(mover(), FALSE));
    if (g_undo.size() > 20) g_undo.erase(g_undo.begin());
}

// Lets go of all that phase 2 froze, but not the own character, parked frozen while the player is another model
void letGo() {
    for (Entity h : g_tp.held)
        if (!(h == g_ownPedFwd()) && ENTITY::DOES_ENTITY_EXIST(h)) ENTITY::FREEZE_ENTITY_POSITION(h, FALSE);
    g_tp.held.clear();
}

// The ground under AT, for a teleport: no answer after two faults (see groundZ).
bool probeGround(Vector3 at, float* z) {
    bool faulted = false;
    if (g_tp.faults >= 2 || groundZ(at, z, &faulted)) return g_tp.faults < 2;
    if (faulted) {
        char l[128];
        snprintf(l, sizeof(l), "ViceMenu: the ground probe faulted at %.0f %.0f (%d for this teleport)", at.x, at.y, ++g_tp.faults);
        logLine(l);
    }
    return false;
}

// Phase 2 and the watch after it: something else has moved the player since (Back to where I was, a respawn)
bool movedSince(Vector3 at) {
    const float dx = at.x - g_tp.at.x, dy = at.y - g_tp.at.y;
    return dx * dx + dy * dy >= 625.f;
}

// Up above the spot, or put at its height with no ground found: g_tp.from is where the player belongs then.
bool upInAir() {
    return g_tp.phase == 1 ||
           (g_tp.phase == 2 && !g_tp.landed && !g_tp.back && !movedSince(ENTITY::GET_ENTITY_COORDS(mover(), FALSE)));
}

// Another move of the menu's own ends a trip that hasn't landed: it would take the player away again.
void endTrip() {
    if (g_tp.phase != 2) g_tp.phase = 0;
}

// Phase 1 from here: up above the spot. FRESH: not on top of another trip.
void hop(bool fresh) {
    if (fresh) rememberSpot(), g_tp.from = g_undo.back();
    g_tp.phase = 1;
    g_tp.until = vl::ticks() + g_tp.wait;
    // One probe where the player stands, on loaded ground: a probe that returns ends any run of faults ViceHook counts
    float here;
    const Vector3 at = ENTITY::GET_ENTITY_COORDS(mover(), FALSE);
    if (ENTITY::HAS_COLLISION_LOADED_AROUND_ENTITY(mover())) groundZ(at, &here);
    teleport(mover(), vec(g_tp.dest.x, g_tp.dest.y, holdZ(g_tp.dest)));
}

void teleportToward(Vector3 dest, const char* label = nullptr, DWORD waitMs = 8000) {
    // One on top of another that still waits for its ground goes back to where the first began, not to a spot with no
    // ground yet. It goes at once, during a scene too: the player can't stay up there.
    const bool fresh = !g_tp.phase || g_tp.phase == 3 || (g_tp.phase == 2 && movedSince(ENTITY::GET_ENTITY_COORDS(mover(), FALSE)));
    letGo();
    g_watchUntil = 0;
    g_tp.back = false;
    g_tp.label = label;
    g_tp.dest = dest;
    g_tp.landed = false;
    g_tp.wait = waitMs;
    g_tp.sceneMax = vl::ticks() + kSceneMaxMs;
    g_tp.look = g_tp.say = 0;
    g_tp.loadedAt = 0;
    g_tp.faults = g_tp.aside = 0;
    g_tp.thingLook = 0;
    if (!sceneHolds() || !fresh) return hop(fresh);
    g_tp.phase = 3;
}

void startWaypointTeleport() {
    if (!HUD::IS_WAYPOINT_ACTIVE()) return notify("No waypoint set");
    teleportToward(MAP::_GET_WAYPOINT_COORDS());
}

void holdStill(Entity e) {
    ENTITY::FREEZE_ENTITY_POSITION(e, TRUE);
    if (std::find(g_tp.held.begin(), g_tp.held.end(), e) == g_tp.held.end()) g_tp.held.push_back(e);
}

// Phase 2 from here: E stays where it is now until the ground there is steady, MS at most.
void holdForGround(Entity e, uint64_t ms, bool again = false) {
    holdStill(e);
    g_tp.again = again;
    g_tp.phase = 2;
    g_tp.at = ENTITY::GET_ENTITY_COORDS(e, FALSE);
    g_tp.since = vl::ticks();
    g_tp.until = g_tp.since + ms;
    g_tp.loadedAt = g_tp.steadyAt = g_tp.look = g_watchUntil = 0;
    g_tp.ground = std::numeric_limits<float>::quiet_NaN();
}

// What is left of the hold's time, for a hold that goes on somewhere else
uint64_t holdLeft() {
    const uint64_t now = vl::ticks();
    return g_tp.until > now ? g_tp.until - now : 0;
}

// The ground never got steady: back where the player was, held there too, 10 s at most.
void putBack(Entity e) {
    g_tp.back = true;
    g_tp.landed = false;
    ENTITY::FREEZE_ENTITY_POSITION(e, FALSE);
    teleport(e, g_tp.from);
    holdForGround(e, 10000);
    notify("The ground did not load: back where you were");
}

uint64_t modelKey(Entity e);

// The model of the thing the spot AT is inside, 0 for none: level rays from two opposite sides that stop at the same
// thing have the spot between them. They start outside, as it isn't known that a ray sees a thing it starts in. The map
// (a wall, a building) and peds don't count. GROUND: the ground's height there. 0 too with a ViceHook older than 0.32.0.
// THING gets the thing itself.
uint64_t thingAround(Vector3 at, float ground, Entity ignore, Entity* thing = nullptr) {
    static auto ray = menuProc<decltype(::raycast)>("raycast");
    if (!ray) return 0;
    for (float reach : {1.f, 2.f, 4.f})
        for (float up : {0.4f, 1.2f})
            for (int a = 0; a < 4; a++) {
                const float x = std::cos(a * 0.7853982f) * reach, y = std::sin(a * 0.7853982f) * reach;
                const Vector3 to = vec(at.x, at.y, ground + up), one = vec(at.x + x, at.y + y, to.z), other = vec(at.x - x, at.y - y, to.z);
                VhRayHit hit{}, back{};
                if (ray(&one, &to, VH_RAY_ALL, ignore, VH_RAY_THROUGH_GLASS, &hit) != 1 || !hit.entity.valid()) continue;
                if (ray(&other, &to, VH_RAY_ALL, ignore, VH_RAY_THROUGH_GLASS, &back) != 1 || !(back.entity == hit.entity)) continue;
                if (ENTITY::IS_ENTITY_A_PED(hit.entity)) continue;
                if (thing) *thing = hit.entity;
                return modelKey(hit.entity);
            }
    return 0;
}

// Room for a person at AT: not inside a thing, and nothing within 0.6 m, the map too
bool roomAt(Vector3 at, float ground, Entity ignore) {
    static auto ray = menuProc<decltype(::raycast)>("raycast");
    for (float up : {0.4f, 1.2f})
        for (int a = 0; a < 8; a++) {
            const Vector3 from = vec(at.x, at.y, ground + up);
            const Vector3 to = vec(at.x + std::cos(a * 0.7853982f) * 0.6f, at.y + std::sin(a * 0.7853982f) * 0.6f, from.z);
            VhRayHit hit{};
            if (!ray || ray(&from, &to, VH_RAY_ALL, ignore, VH_RAY_THROUGH_GLASS, &hit) != 0) return false;
        }
    return !thingAround(at, ground, ignore);
}

// No wall, window, fence or other thing between A and B, 1.2 m over the ground at each: only THING may be in the way. Asked from both
// ends: the one inside THING may not see it, and the other one would stop at it and miss a wall on its far side.
bool openBetween(Vector3 a, Vector3 b, Entity thing, Entity ignore) {
    static auto ray = menuProc<decltype(::raycast)>("raycast");
    for (int way = 0; way < 2; way++) {
        VhRayHit hit{};
        const int got = ray ? ray(way ? &b : &a, way ? &a : &b, VH_RAY_ALL, ignore, VH_RAY_GLASS_STOPS, &hit) : -2;
        if (got != 0 && !(got == 1 && hit.entity.valid() && hit.entity == thing)) return false;
    }
    return true;
}

// Phase 2, just before the player on foot is let go at AT. A spot can be inside a solid thing: 958 660 is in the middle
// of a hedge, and the player ended inside it, now and then on its top 4 m over the ground. So the nearest spot with room
// is taken instead, one tried a frame. TRUE while it looks or has moved the player, who is held there anew.
bool stepAside(Entity e, Vector3 at) {
    constexpr float kRings[] = {1.f, 1.5f, 2.f, 3.f, 4.5f, 6.f};
    char l[260];
    if (g_tp.aside < 0) return false;
    if (!g_tp.aside) {
        const uint64_t thing = thingAround(at, g_tp.ground, e, &g_tp.thing);
        g_tp.aside = thing ? 1 : -1;
        if (!thing) return false;
        g_tp.tried.clear();
        snprintf(l, sizeof(l), "ViceMenu: teleport: %.1f %.1f is inside a thing (model %016llx), looking for room beside it", at.x, at.y,
                 static_cast<unsigned long long>(thing));
        logLine(l);
        return true;
    }
    const int i = g_tp.aside++ - 1;
    if (i >= static_cast<int>(std::size(kRings)) * 8) {
        g_tp.aside = -2;
        snprintf(l, sizeof(l), "ViceMenu: teleport: no room within 6 m, so it stays there (%s)", g_tp.tried.c_str());
        logLine(l);
        return false;
    }
    const float turn = i % 8 * 0.7853982f;
    const Vector3 p = vec(at.x + std::cos(turn) * kRings[i / 8], at.y + std::sin(turn) * kRings[i / 8], at.z);
    float z = 0, w = 0;
    // Another floor, a roof or a drop is no spot beside it, and neither is water
    char no = 0;
    if (!probeGround(p, &z) || std::fabs(z - g_tp.ground) > 1.5f) no = 'g';
    else if (water::calmWater(vec(p.x, p.y, 500.f), &w) && w > z + 0.5f) no = 'w';
    else if (!roomAt(p, z, e)) no = 'r';
    else if (!openBetween(vec(at.x, at.y, g_tp.ground + 1.2f), vec(p.x, p.y, z + 1.2f), g_tp.thing, e)) no = 'b';
    if (no) {
        g_tp.tried += no;
        return true;
    }
    snprintf(l, sizeof(l), "ViceMenu: teleport: moved %.1f m beside it, to %.1f %.1f, ground %.2f (%s)", kRings[i / 8], p.x, p.y, z, g_tp.tried.c_str());
    logLine(l);
    g_tp.aside = -2;
    g_tp.dest.x = p.x, g_tp.dest.y = p.y;
    teleport(e, vec(p.x, p.y, z + 1.0f));
    holdForGround(e, std::max<uint64_t>(holdLeft(), 5000));
    return true;
}

// For a while after the player was let go: the ground there can still unload. Then the player, and the car they came
// in, are held again, and put back on the landing spot if they sank.
void watchLanding() {
    const uint64_t now = vl::ticks();
    if (now < g_tp.look) return;
    g_tp.look = now + 100;
    const Entity e = mover();
    const Vector3 at = ENTITY::GET_ENTITY_COORDS(e, FALSE), spot = g_tp.at;
    if (now > g_watchUntil || movedSince(at)) {
        g_watchUntil = 0;
        return;
    }
    if (std::find(g_tp.watched.begin(), g_tp.watched.end(), e) == g_tp.watched.end()) g_tp.watched.push_back(e);
    const bool loaded = ENTITY::HAS_COLLISION_LOADED_AROUND_ENTITY(e) != FALSE;
    float z = std::numeric_limits<float>::quiet_NaN();
    const int faults = g_tp.faults;
    const bool got = loaded && probeGround(spot, &z);
    // A probe that faulted says nothing about the ground: then loaded has to do
    const bool same = loaded && (got ? std::fabs(z - g_tp.ground) < 0.5f : faults >= 2 || g_tp.faults > faults);
    // Gone, the own character parked while the player is another model, or the player in the car: not on its own
    auto skip = [&](Entity h) {
        return !ENTITY::DOES_ENTITY_EXIST(h) || h == g_ownPedFwd() || (h == me() && !(h == e));
    };
    // Under the landing spot and under the ground there. The spot is 1 m above the ground and a car comes to rest at
    // about ground height, so 1.5 m. Down a step or a slope is no fall, and neither is walking under a roof. With no
    // answer about the ground it takes 2.5 m.
    auto close = [&](const Vector3& p) {
        const float dx = p.x - spot.x, dy = p.y - spot.y;
        return dx * dx + dy * dy < 9.f;
    };
    auto sunk = [&](Entity h) {
        const Vector3 p = ENTITY::GET_ENTITY_COORDS(h, FALSE);
        if (!close(p) || p.z >= spot.z - 1.5f) return false;
        float under = 0;
        if (!loaded || !probeGround(p, &under)) return p.z < spot.z - 2.5f;
        return p.z < under - 0.5f && under < spot.z + 1.f;
    };
    std::vector<Entity> sank;
    for (Entity h : g_tp.watched)
        if (!skip(h) && sunk(h)) sank.push_back(h);
    char l[200];
    // A thing can get solid after the let-go, with the player still at the spot or up on top of it. Not a car: it can drive there.
    if (sank.empty() && same && g_tp.aside == -1 && e == me() && now >= g_tp.thingLook) {
        g_tp.thingLook = now + 500;
        const float dx = at.x - spot.x, dy = at.y - spot.y;
        Entity thing{};
        const uint64_t model = dx * dx + dy * dy < 2.25f ? thingAround(spot, g_tp.ground, e, &thing) : 0;
        if (model && !ENTITY::IS_ENTITY_A_VEHICLE(thing)) {
            snprintf(l, sizeof(l), "ViceMenu: teleport: the spot is inside a thing (model %016llx) %llu ms after the let-go, z %.1f, looking for room beside it",
                     static_cast<unsigned long long>(model), static_cast<unsigned long long>(now - (g_watchUntil - kWatchMs)), at.z);
            logLine(l);
            g_tp.aside = 1;
            g_tp.thing = thing;
            g_tp.tried.clear();
            teleport(e, spot);
            return holdForGround(e, std::max<uint64_t>(holdLeft(), 5000));
        }
    }
    // With the hold's time used up, only a real fall counts
    if (sank.empty() && (same || now > g_tp.until)) return;
    snprintf(l, sizeof(l), "ViceMenu: teleport: the landing gave way %llu ms after it: loaded %d, ground %.1f (was %.1f), z %.1f (was %.1f), sank %d",
             static_cast<unsigned long long>(now - (g_watchUntil - kWatchMs)), loaded, z, g_tp.ground, at.z, spot.z, static_cast<int>(sank.size()));
    logLine(l);
    if (now > g_tp.until) return putBack(e);
    // Only what sank goes back up, and the player on foot who stands where the car goes: on top of it, not into it.
    if (!sank.empty() && e == me() && close(at) && std::find(sank.begin(), sank.end(), e) == sank.end()) sank.push_back(e);
    for (Entity h : sank) teleport(h, vec(spot.x, spot.y, spot.z + (h == me() && g_tp.watched.size() > 1 ? 2.f : 0.f)));
    for (Entity h : g_tp.watched)
        if (!skip(h)) holdStill(h);
    holdForGround(e, holdLeft(), true);
    if (close(at)) g_tp.at = spot;  // the next watch goes by the landing too, not by a spot 1 m down or 2 m up
}

void tickWaypointTeleport() {
    const bool holds = sceneHolds();  // with no trip on too: one can start just after a scene
    if (!g_tp.phase) {
        if (g_watchUntil) watchLanding();
        return;
    }
    Entity e = mover();
    Vector3 d = g_tp.dest;
    if (g_tp.phase == 3) {
        const uint64_t now = vl::ticks();
        const bool go = !holds || now >= g_tp.sceneMax;
        if (go || now >= g_tp.look) {
            g_tp.look = now + 500;
            const Vector3 at = ENTITY::GET_ENTITY_COORDS(e, FALSE);
            char l[160];
            snprintf(l, sizeof(l), "ViceMenu: teleport: %s the game's scene, scene %d, gameplay camera %d, at %.1f %.1f %.1f",
                     go ? "goes after" : "waits for", AUDIO::_0x5729033625EDA6F2() != FALSE, CAM::IS_GAMEPLAY_CAM_RENDERING() != FALSE,
                     at.x, at.y, at.z);
            logLine(l);
        }
        if (go) return hop(true);
        // Only with the game in view: out of it notices don't time out, and they'd all show at once later.
        if (now >= g_tp.say && gameInView()) {
            g_tp.say = now + 5000;  // a notice stays 4.5 s
            notify("The teleport waits for the game to finish loading");
        }
        return;
    }
    if (g_tp.phase == 2) {
        // Collision that loaded around the held spot 150 m up can stop short of the ground: in an M29 run the player was
        // put on ground at z 4 and fell through to -134. Held still until it reads as loaded here and the ground stays at
        // one height, both for kSteadyMs without a break.
        // Time running out is no reason to let go: a test car went through a street that took over 5 s (2026-12-22).
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(e, FALSE);
        STREAMING::REQUEST_COLLISION_AT_COORD(at);
        holdStill(e);
        const uint64_t now = vl::ticks();
        g_tp.loadedAt = ENTITY::HAS_COLLISION_LOADED_AROUND_ENTITY(e) ? (g_tp.loadedAt ? g_tp.loadedAt : now) : 0;
        // The ground is asked after half a second of loaded, as in phase 1. Loaded alone has to do back where the player
        // was, or where something else has put them (it can be indoors or on water), and after two faults.
        float z = std::numeric_limits<float>::quiet_NaN();
        const bool ask = g_tp.loadedAt && now - g_tp.loadedAt >= 500;
        const bool blind = g_tp.back || g_tp.faults >= 2 || movedSince(at);
        const bool got = ask && !blind && probeGround(at, &z);
        if (blind ? ask : got && std::fabs(z - g_tp.ground) < 0.2f) {
            if (!g_tp.steadyAt) g_tp.steadyAt = now;
        } else {
            g_tp.ground = got ? z : std::numeric_limits<float>::quiet_NaN();
            g_tp.steadyAt = 0;
        }
        const bool steady = g_tp.steadyAt && now - g_tp.steadyAt >= kSteadyMs;
        char l[160];
        if (now >= g_tp.look) {
            g_tp.look = now + 500;
            snprintf(l, sizeof(l), "ViceMenu: teleport: held %llu ms, scene %d, loaded %d, at the spot %d, ground %.2f, z %.2f", static_cast<unsigned long long>(now - g_tp.since),
                     AUDIO::_0x5729033625EDA6F2() != FALSE, g_tp.loadedAt != 0, ENTITY::HAS_COLLISION_LOADED_AROUND_POSITION(g_tp.at) != FALSE, z, at.z);
            logLine(l);
        }
        // Loaded just now, at the end of the time or after a pause: it gets its second too
        if (!steady && (now <= g_tp.until || g_tp.steadyAt || (g_tp.loadedAt && now - g_tp.loadedAt < 1000))) return;
        // Under the ground (a ped's own height is about 1 m above its feet). Held once more by the watch, only the street
        // of the landing counts, not a bridge or a roof over the player.
        const bool under = steady && !blind && at.z < g_tp.ground + (e == me() ? 0.5f : -0.5f) &&
                           (!g_tp.again || std::fabs(g_tp.ground - g_tp.street) < 1.f);
        const bool lift = under || (steady && !blind && !g_tp.landed && at.z > g_tp.ground + 3.f);
        const bool goBack = (!steady && !g_tp.back && !movedSince(at)) || (under && now > g_tp.until);
        if (steady && !blind && !lift && !goBack && g_tp.landed && !g_tp.again && e == me() && stepAside(e, at)) return;
        snprintf(l, sizeof(l), "ViceMenu: teleport: %s after %llu ms, steady %d, ground %.1f, z %.1f",
                 goBack ? "put back" : lift ? "put on the ground" : "let go", static_cast<unsigned long long>(now - g_tp.since), steady, g_tp.ground, at.z);
        logLine(l);
        if (goBack) return putBack(e);
        if (lift) {
            // Left up high as no ground was found, and now there is some, or the ground came up over the player as it
            // loaded: onto it (onto the water over it, if there is any), held there too
            float w = 0;
            const bool wet = water::calmWater(vec(at.x, at.y, 500.f), &w) && w > g_tp.ground + 0.5f;
            teleport(e, vec(at.x, at.y, (wet ? w : g_tp.ground) + 1.0f));
            g_tp.landed = true;
            return holdForGround(e, holdLeft(), g_tp.again);
        }
        if (!g_tp.again) g_tp.street = g_tp.ground;
        // The watch asks at the landing spot, so what it goes by comes from there too: the player can have walked up a step
        float spotGround;
        if (!blind && probeGround(g_tp.at, &spotGround)) g_tp.ground = spotGround;
        g_tp.watched = g_tp.held;
        letGo();
        g_tp.phase = 0;
        g_watchUntil = steady && !g_tp.back && !movedSince(at) ? now + kWatchMs : 0;
        return;
    }
    STREAMING::REQUEST_COLLISION_AT_COORD(vec(d.x, d.y, holdZ(d)));
    float z = 0;
    // Collision must read as loaded for half a second before the ground is asked: right after a hop it can still
    // speak for the old spot. After two faults this teleport stops asking.
    const bool loaded = ENTITY::HAS_COLLISION_LOADED_AROUND_ENTITY(e) != FALSE;
    const uint64_t now = vl::ticks();
    g_tp.loadedAt = loaded ? (g_tp.loadedAt ? g_tp.loadedAt : now) : 0;
    if (loaded && now - g_tp.loadedAt >= 500 && probeGround(d, &z)) {
        // Ground under water (a region's point off a key's shore, Corsair Key, area 10, in M29 runs): the nearest dry
        // ground within 150 m instead, if there is any. A probe that faults ends the search (ViceHook stops the native
        // after three in a row).
        float w = 0;
        if (water::calmWater(vec(d.x, d.y, 500.f), &w) && w > z + 0.5f) {
            bool dry = false, fault = false;
            for (float r : {5.f, 10.f, 20.f, 30.f, 50.f, 75.f, 100.f, 150.f}) {
                const int steps = r > 30.f ? 16 : 8;
                for (int a = 0; a < steps && !dry && !fault; a++) {
                    const float t = a * 6.283185f / steps;
                    const Vector3 p = vec(d.x + r * std::cos(t), d.y + r * std::sin(t), 0.f);
                    float gz = 0;
                    if (groundZ(p, &gz, &fault) && gz > w + 0.2f) d.x = p.x, d.y = p.y, z = gz, dry = true;
                }
            }
            if (fault) g_tp.faults++;
        }
        teleport(e, vec(d.x, d.y, z + 1.0f));
        holdForGround(e, 30000);
        g_tp.landed = true;
        if (g_tp.label) notifyf("At %s", g_tp.label);
        else notify("Teleported to the waypoint");
    } else if (vl::ticks() > g_tp.until) {
        // No ground found: the waypoint's own height, if it has one, else stay up high. Both held like ground above;
        // water needs no hold.
        g_tp.phase = 0;
        if (d.z > 1.f) {
            teleport(e, vec(d.x, d.y, d.z + 1.0f));
            holdForGround(e, 30000);
            if (g_tp.label) notifyf("At %s (its ground did not load: placed at its height)", g_tp.label);
            else notify("Ground did not load: placed at the waypoint height");
        } else if (float w; water::calmWater(vec(d.x, d.y, holdZ(d)), &w)) {
            teleport(e, vec(d.x, d.y, w + 1.0f));
            if (g_tp.label) notifyf("At %s (no ground found: on the water)", g_tp.label);
            else notify("No ground found: on the water");
        } else {
            holdForGround(e, 30000);
            notify("Ground did not load: left above the waypoint");
        }
    } else {
        teleport(e, vec(d.x, d.y, holdZ(d)));  // hold position while the area loads
    }
}

// Spawning: 5 m in front of the player; vehicles face the player's way, peds face the player.
enum SpawnKind { SPAWN_VEHICLE, SPAWN_OBJECT, SPAWN_PED };
Entity spawnModel(int kind, const SpawnModel& m) {
    Ped p = me();
    Vector3 at = ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(p, vec(0, 5, 0));
    float h = ENTITY::GET_ENTITY_HEADING(p);
    Entity e{};
    BOOL ok = kind == SPAWN_VEHICLE ? spawnVehicle(m.key, at, h, &e)
              : kind == SPAWN_PED   ? spawnPed(m.key, at, h + 180.f * kRad, &e)
                                    : spawnObject(m.key, at, &e);
    if (!ok) {
        notifyf("The game refused %s (ViceHook.log says why)", m.label());
        return Entity{};
    }
    if (kind == SPAWN_VEHICLE && S.enterSpawned) PED::SET_PED_INTO_VEHICLE(p, e, -1);
    notifyf("Spawned %s", m.label());
    if (kind == SPAWN_OBJECT) g_props.push_back({e, m.key, m.name});
    g_recent.erase(std::remove(g_recent.begin(), g_recent.end(), m.key), g_recent.end());
    g_recent.insert(g_recent.begin(), m.key);
    if (g_recent.size() > kMaxRecent) g_recent.resize(kMaxRecent);
    g_dirtyPages = true;
    return e;
}

// Every spawn list and the add-on models, with the kind each spawns as.
template <typename F> void forEachModel(F f) {
    auto shelf = [&](const SpawnShelf& s, int kind) {
        for (int g = 0; g < s.count; g++)
            for (int i = 0; i < s.groups[g].count; i++) f(s.groups[g].models[i], kind);
    };
    shelf(kVehicles, SPAWN_VEHICLE);
    shelf(kPeds, SPAWN_PED);
    for (auto& s : kProps) shelf(s, SPAWN_OBJECT);
    for (const SpawnModel* m : addonModels(lh::VEHICLE)) f(*m, SPAWN_VEHICLE);
    for (const SpawnModel* m : addonModels(lh::PED)) f(*m, SPAWN_PED);
}

const SpawnModel* findByKey(uint64_t key, int* kind) {
    const SpawnModel* found = nullptr;
    forEachModel([&](const SpawnModel& m, int k) {
        if (!found && m.key == key) found = &m, *kind = k;
    });
    return found;
}

// What the game says a key is: a ped, a vehicle, or else an object. natives.h types the key as a 32-bit Hash, which cuts it.
int gameKind(uint64_t key) {
    if (vh::invoke<BOOL>(0x292E82253C0F6216ull, key)) return SPAWN_PED;      // IS_MODEL_A_PED
    if (vh::invoke<BOOL>(0xD21824F5CAB09D98ull, key)) return SPAWN_VEHICLE;  // IS_MODEL_A_VEHICLE
    return SPAWN_OBJECT;
}

bool isFav(uint64_t key) { return std::find(g_favs.begin(), g_favs.end(), key) != g_favs.end(); }

const SpawnModel* findModel(const char* name) {
    auto in = [name](const SpawnShelf& s) -> const SpawnModel* {
        for (int g = 0; g < s.count; g++)
            for (int i = 0; i < s.groups[g].count; i++)
                if (!strcmp(s.groups[g].models[i].name, name)) return &s.groups[g].models[i];
        return nullptr;
    };
    if (auto m = in(kVehicles)) return m;
    if (auto m = in(kPeds)) return m;
    for (auto& s : kProps)
        if (auto m = in(s)) return m;
    for (lh::ModelKind kind : {lh::VEHICLE, lh::PED})
        for (const SpawnModel* m : addonModels(kind))
            if (!strcmp(m->name, name)) return m;
    return nullptr;
}

// Vehicle looks are recipes, one per part slot (ids: the save editor's vehparts.json). Adding one replaces the
// slot's current one: seen in game 2026-12-10 (VIctory), the paint changed with each add and nothing was removed.
// The Looks page shows what was set here; the vehicle's own parts can be read (getVehicleParts), but it doesn't yet.
void addLook(Vehicle v, int slot, int option) {
    _UNNAMED::_0xF8D9720AB9633C40(v, static_cast<int>(kLooks[slot].ids[option]));
}

bool sameEntity(Entity a, Entity b) { return a.a == b.a && a.b == b.b; }

// The parts kept are for one vehicle: another one starts with none.
void noteVehicle(Vehicle v) {
    if (sameEntity(v, g_lookVeh)) return;
    g_lookVeh = v;
    std::fill(std::begin(g_lookSet), std::end(g_lookSet), -1);
    std::fill(std::begin(g_perfSet), std::end(g_perfSet), -1);
}

// ViceMenu's garage keeps the looks set here, on the vehicle they were set on (Garage, the Lua mod, keeps every part).
bool applyLook(int slot, int option) {
    Vehicle v = myVehicle();
    if (!v.valid()) { notify("Get in a vehicle first"); return false; }
    noteVehicle(v);
    addLook(v, slot, option);
    g_lookSet[slot] = option;
    return true;
}

// Gives each weapon of kWeapons groups [from, to) in turn (each waits a frame or more for the game's task). The game's
// LOADOUT_CHEAT_* sets that 0.6.0 offered are in no game file, so the sets are these groups now. everyOnly skips the
// groups "Give every weapon" leaves out (tools, sports items, Other: #18); they are still given alone or as a group.
int giveGroups(size_t from, size_t to, bool everyOnly = false) {
    int gave = 0, all = 0;
    for (size_t g = from; g < to; g++)
        if (!everyOnly || kWeapons[g].every)
            for (int i = 0; i < kWeapons[g].count; i++, all++) gave += giveWeapon(me(), kWeapons[g].weapons[i].key) != FALSE;
    notifyf("Gave %d of %d weapons", gave, all);
    return gave;
}

// The 64-bit model key (the natives header's GET_ENTITY_MODEL is typed 32-bit).
uint64_t modelKey(Entity e) { return vh::invoke<uint64_t>(0x6DEF2C9A2589560Cull, e); }

// Change model. SET_PLAYER_MODEL does nothing in 1.0.2.1 (it queues a request no code reads; docs/research/
// player-model.md), so the player moves into a new ped of the model, as the game's own lead switch does:
// _0x0AB768C90340657C is CHANGE_PLAYER_PED, and the game passes (GET_PLAYER_INDEX(), ped, FALSE, TRUE, FALSE).
void park(Ped p, bool on);
void deletePed(Ped p);
Ped g_ownPed;    // the player's own character, parked while they are another model; none while they are themselves
Ped g_modelPed;  // the ped made for the model they are now: the only one Change model ever deletes
Ped g_ownPedFwd() { return g_ownPed; }

// Kept for the run too (vm::setRunValue, the process environment on Windows), which outlives a plugin reload (Insert):
// the new ViceMenu reads it back, so Back to my own character still works after one.
void rememberPeds() {
    char v[80] = "";
    if (g_ownPed.valid())
        snprintf(v, 80, "%llx %llx %llx %llx", (unsigned long long)g_ownPed.a, (unsigned long long)g_ownPed.b,
                 (unsigned long long)g_modelPed.a, (unsigned long long)g_modelPed.b);
    vm::setRunValue("changed_model", v);
}

void recallPeds() {
    unsigned long long n[4];
    const std::string v = vm::runValue("changed_model");
    if (sscanf(v.c_str(), "%llx %llx %llx %llx", &n[0], &n[1], &n[2], &n[3]) == 4)
        g_ownPed = {n[0], n[1]}, g_modelPed = {n[2], n[3]};
}

// The yes to askModel's question counts until the game closes, so it is kept the same way.
bool g_modelRiskYes;
void rememberRiskYes() {
    g_modelRiskYes = true;
    vm::setRunValue("model_risk", "1");
}
void recallRiskYes() { g_modelRiskYes = vm::runValue("model_risk") == "1"; }

// The game gave the player another ped since the change (a load, a respawn): nothing to undo, the own one is put back.
bool forgetIfReplaced() {
    if (!g_ownPed.valid() || sameEntity(me(), g_modelPed)) return false;
    if (ENTITY::DOES_ENTITY_EXIST(g_ownPed)) park(g_ownPed, false);
    deletePed(g_modelPed);  // ours, and the player has left it
    g_ownPed = g_modelPed = Ped{};
    rememberPeds();
    return true;
}

bool switchTo(Ped p) {
    BOOL said = _UNNAMED::_0x0AB768C90340657C(PLAYER::GET_PLAYER_INDEX(), p, FALSE, TRUE, FALSE);
    for (int i = 0; i < 10 && !sameEntity(me(), p); i++) WAIT(0);
    if (!sameEntity(me(), p)) {
        char l[96];
        snprintf(l, sizeof(l), "ViceMenu: CHANGE_PLAYER_PED returned %d and the player ped did not change", said);
        logLine(l);
        return false;
    }
    return true;
}

void deletePed(Ped p) {
    if (ENTITY::DOES_ENTITY_EXIST(p)) ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&p));
}

// Parked: hidden, not solid, held where it is, unhurt.
void park(Ped p, bool on) {
    ENTITY::SET_ENTITY_VISIBLE(p, !on);
    ENTITY::SET_ENTITY_COLLISION(p, !on, !on, FALSE);
    ENTITY::FREEZE_ENTITY_POSITION(p, on);
    ENTITY::SET_ENTITY_INVINCIBLE(p, on);
}

// The game's saves read the player some frames after they are queued: one queued or running now would take the model.
bool gameSaving() {
    return autosaveRunning() == 1 || MISC::_GET_STATUS_OF_SAVEGAME_OPERATION(0) == 1 ||
           MISC::_GET_STATUS_OF_SAVEGAME_OPERATION(1) == 1;
}

// Long: the hold must outlast the pause menu, where scripts may not run. guardSaves ends it as soon as it can.
constexpr DWORD kSaveHoldMs = 600000;
// ViceMenu holds the game's saves: from changeModel until guardSaves lets them go. Idle, it leaves the hold alone, so a
// plugin can hold saves itself (holdGameSaves has one holder).
bool g_holdingSaves;
// The pause menu's Save too (B92): refused, not made later, with a line that says why. Its time runs only while scripts
// run, so a minute covers the frames spawnPed waits. A ViceHook older than that leaves those saves alone.
constexpr DWORD kPauseSaveHoldMs = 60000;
void holdPause(DWORD ms) {
    static auto hold = menuProc<decltype(::holdPauseSave)>("holdPauseSave");
    if (hold) hold(ms, tr("Not saved: you are another model. Change back first"));
}

// How far the middle of the ped (or car) P is above what is under it: a ray straight down, so a floor inside a building, a
// bridge or a car's roof counts. groundZ looks down from 1000 m, and finds the roof over a player who is inside. -1 with
// nothing within REACH metres under it, or with a ViceHook older than 0.32.0.
float heightOverGround(Entity p, float reach = 3.f) {
    static auto ray = menuProc<decltype(::raycast)>("raycast");
    const Vector3 from = ENTITY::GET_ENTITY_COORDS(p, FALSE), to = vec(from.x, from.y, from.z - reach);
    VhRayHit hit{};
    return ray && ray(&from, &to, VH_RAY_ALL, p, VH_RAY_THROUGH_GLASS, &hit) == 1 ? from.z - hit.pos.z : -1.f;
}

// Where the feet of the ped P are. A ped's position is the middle of its body, but SET_ENTITY_COORDS takes the place
// under the feet: a body put at another's position hangs in the air, as high as that middle was. FALSE, and P's position
// as it is, for one that doesn't stand on the ground (it swims, falls or jumps) or has none near under it.
bool feetOf(Ped p, Vector3* at) {
    *at = ENTITY::GET_ENTITY_COORDS(p, FALSE);
    if (PED::IS_PED_SWIMMING(p) || ENTITY::IS_ENTITY_IN_WATER(p) || PED::IS_PED_FALLING(p) || PED::IS_PED_JUMPING(p)) return false;
    const float over = heightOverGround(p);
    if (over < 0) return false;
    at->z -= over;
    return true;
}

// For ViceHook.log: how high the body stands after a change, and how high the one before stood.
void logStand(float before, bool stood) {
    static const bool measures = menuProc<decltype(::raycast)>("raycast") != nullptr;
    if (!measures)
        return logLine("ViceMenu: change model: not put on the ground: this ViceHook can't measure how high a body stands");
    char l[200];
    snprintf(l, sizeof(l), "ViceMenu: change model: the middle of the body was %.2f m over the ground, the new one is %.2f m over it%s", before,
             heightOverGround(me()), stood ? "" : " (not put on the ground: the one before didn't stand on it)");
    logLine(l);
}

// A ViceHook without holdPauseSave (an old one, another project's, or ViceHook for Linux, where it is a stub) can't refuse that Save, and a save made as a
// model can load as the other lead. So the first change of a game run waits for a yes there. A yes counts until the game
// closes.
bool g_modelAsked;
std::function<void()> g_modelAskThen;  // the change that waits
void askModel();  // menu/pages/model.cpp: the question
bool modelRiskTaken() {
    static const bool refuses = menuProc<decltype(::holdPauseSave)>("holdPauseSave") != nullptr;
    return refuses || g_modelRiskYes;
}
// TRUE when CHANGE can go ahead now. Else the question is up, and CHANGE runs on its yes.
bool mayChangeModel(std::function<void()> change) {
    if (modelRiskTaken()) return true;
    g_modelAsked = true;
    g_modelAskThen = std::move(change);
    askModel();
    return false;
}

bool changeModel(const SpawnModel& m) {
    if (myVehicle().valid()) return notify("Get out of the vehicle first"), false;
    if (!mayChangeModel([name = std::string(m.label()), key = m.key] { changeModel(SpawnModel{name.c_str(), key}); })) return false;
    holdGameSaves(kSaveHoldMs);  // from now on the game's saves wait (guardSaves)
    holdPause(kPauseSaveHoldMs);
    g_holdingSaves = true;
    if (gameSaving()) return notify("The game is saving: try again in a moment"), false;
    forgetIfReplaced();
    Ped cur = me();
    const float before = heightOverGround(cur);
    Vector3 at = ENTITY::GET_ENTITY_COORDS(cur, FALSE), feet;
    const bool stood = feetOf(cur, &feet);
    float h = ENTITY::GET_ENTITY_HEADING(cur);
    park(cur, true);  // out of the new ped's way
    Ped e{};
    if (!spawnPed(m.key, at, h, &e)) {
        park(cur, false);
        return notifyf("The game refused %s (ViceHook.log says why)", m.label()), false;
    }
    // again: a save a game script queued on another thread as the hold went on has shown by now (spawnPed waits frames)
    if (gameSaving()) {
        deletePed(e);
        park(cur, false);
        return notify("The game is saving: try again in a moment"), false;
    }
    if (stood) teleport(e, feet);
    if (!switchTo(e)) {
        deletePed(e);
        park(cur, false);
        return notifyf("The game would not let you be %s", m.label()), false;
    }
    if (!g_ownPed.valid()) g_ownPed = cur;
    else deletePed(cur);  // the last model's ped (forgetIfReplaced made sure it is)
    g_modelPed = e;
    rememberPeds();
    logStand(before, stood);
    notifyf("You are now %s", m.label());
    return true;
}

uint64_t g_modelAgain;                 // #72: the model a save took the player out of (modelAfterSave)
Ped g_againOwn;                        // the own ped that Back gave: another one (a load, a mission) cancels it
uint64_t g_againSince, g_quietSince;  // when no save was held any more; when the game last stopped saving
bool g_againSaw;                       // a save was seen running since none was held

bool backToOwn() {
    g_modelAgain = 0;  // Back by hand: they stay themselves (guardSaves sets it again after its own Back)
    if (!g_ownPed.valid() || forgetIfReplaced()) return notify("You are already your own character"), false;
    Ped own = g_ownPed, cur = me();
    // g_ownPed stays set: the player is still the model, so guardSaves must go on holding the saves
    if (!ENTITY::DOES_ENTITY_EXIST(own)) return notify("Your own character is gone: load a save"), false;
    if (myVehicle().valid()) return notify("Get out of the vehicle first"), false;
    const float before = heightOverGround(cur);
    Vector3 feet;
    const bool stood = feetOf(cur, &feet);
    teleport(own, feet);
    ENTITY::SET_ENTITY_HEADING(own, ENTITY::GET_ENTITY_HEADING(cur));
    park(cur, true);
    park(own, false);
    if (!switchTo(own)) {
        park(own, true);
        park(cur, false);
        return notify("The game would not switch you back"), false;
    }
    deletePed(cur);
    g_ownPed = g_modelPed = Ped{};
    rememberPeds();
    logStand(before, stood);
    notify("You are your own character again");
    return true;
}

// The ped the player aims at, else the nearest other ped within 30 m: GET_CLOSEST_PED writes it through its pointer.
Ped nearestPed() {
    Ped p = me();
    alignas(16) Ped t{};  // the game writes through these with aligned stores: see groundZ
    if (PLAYER::GET_ENTITY_PLAYER_IS_FREE_AIMING_AT(PLAYER::GET_PLAYER_INDEX(), reinterpret_cast<Any>(&t)) && t.valid() &&
        ENTITY::IS_ENTITY_A_PED(t) && t != p)
        return t;
    // The own character, parked where the player became another model, would be the nearest: out of the way meanwhile
    const bool parked = g_ownPed.valid() && g_ownPed != p && ENTITY::DOES_ENTITY_EXIST(g_ownPed);
    const Vector3 at = ENTITY::GET_ENTITY_COORDS(p, FALSE), ownAt = parked ? ENTITY::GET_ENTITY_COORDS(g_ownPed, FALSE) : at;
    if (parked) ENTITY::SET_ENTITY_COORDS_NO_OFFSET(g_ownPed, vec(ownAt.x, ownAt.y, ownAt.z - 200.f), FALSE, FALSE, FALSE, 0.f);
    alignas(16) uint64_t out[2] = {};
    BOOL found = PED::GET_CLOSEST_PED(at, 30.f, TRUE, TRUE, reinterpret_cast<Any>(out), FALSE, FALSE, FALSE, FALSE);
    if (parked) ENTITY::SET_ENTITY_COORDS_NO_OFFSET(g_ownPed, ownAt, FALSE, FALSE, FALSE, 0.f);
    if (!found) return Ped{};
    Ped c{out[0], out[1]};
    return c.valid() && c != p && c != g_ownPed && ENTITY::DOES_ENTITY_EXIST(c) ? c : Ped{};
}

// Play as the nearest NPC: the player moves into that ped itself, with its own look. Back to my own character deletes
// it as it deletes a model's ped, as Change model does.
bool playAs(Ped t) {
    if (myVehicle().valid()) return notify("Get out of the vehicle first"), false;
    if (!t.valid()) return notify("No one near you: aim at someone or go closer"), false;
    if (!mayChangeModel([t] { playAs(ENTITY::DOES_ENTITY_EXIST(t) ? t : Ped{}); })) return false;
    holdGameSaves(kSaveHoldMs);
    holdPause(kPauseSaveHoldMs);
    g_holdingSaves = true;
    if (gameSaving()) return notify("The game is saving: try again in a moment"), false;
    forgetIfReplaced();
    Ped cur = me();
    TASK::CLEAR_PED_TASKS_IMMEDIATELY(t, FALSE, TRUE);
    if (!switchTo(t)) return notify("The game would not let you be that ped"), false;
    park(cur, true);
    if (!g_ownPed.valid()) g_ownPed = cur;
    else deletePed(cur);
    g_modelPed = t;
    rememberPeds();
    notify("You are now the nearest NPC");
    return true;
}

// Wear the nearest NPC's look: a new ped of that NPC's model, as Change model makes one.
bool wearLook(Ped t) {
    if (!t.valid()) return notify("No one near you: aim at someone or go closer"), false;
    int kind = -1;
    const uint64_t key = modelKey(t);
    const SpawnModel* m = findByKey(key, &kind);
    static std::string name;
    name = m ? m->label() : vm::hex64(key);
    return changeModel(SpawnModel{name.c_str(), key});
}

// Animal abilities, for the animal the player is. TASK_JUMP does nothing on an animal the player controls and neither
// does SET_ENTITY_VELOCITY (tried in game 2026-12-16), so the jump is a hop the menu makes: unfrozen, then lifted.
void animalJump() {
    Ped a = me();
    ENTITY::FREEZE_ENTITY_POSITION(a, FALSE);
    teleport(a, ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(a, vec(0, 1.f, 1.6f)));
}
// A bite (40 health) on a ped within 3 m; one further off gets the game's own animal charge first.
bool animalAttack(Ped t) {
    if (!t.valid()) return notify("No one near you: aim at someone or go closer"), false;
    Ped a = me();
    Vector3 p = ENTITY::GET_ENTITY_COORDS(a, FALSE), q = ENTITY::GET_ENTITY_COORDS(t, FALSE);
    if ((p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y) + (p.z - q.z) * (p.z - q.z) > 9.f) {
        TASK::TASK_COMBAT_ANIMAL_CHARGE_PED(a, t, 0, TRUE);
        return notify("Too far to bite: get within 3 m"), false;
    }
    const int hp = ENTITY::GET_ENTITY_HEALTH(t);
    ENTITY::SET_ENTITY_HEALTH(t, hp > 40 ? hp - 40 : 0, a, FALSE, FALSE);
    return true;
}
bool animalFly() {
    Ped p = me();
    if (!ENTITY::_GET_IS_BIRD(p)) return notify("Only birds fly"), false;
    TASK::TASK_FLY_TO_COORD(p, 1.f, ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(p, vec(0, 60, 25)), TRUE, FALSE);
    return true;
}

// A save made as a model loads as another lead (docs/research/player-model.md), so the game's own saves wait while
// the player is changed: back to the own character first; the save goes the frame after (ViceHook queues it then).
// shortcut: in a vehicle Back refuses, so the save waits until the player gets out; Back in a seat would end that.
// Returns the saves waiting (holdGameSaves).
uint32_t guardSaves() {
    Ped p = me();
    bool changed = g_ownPed.valid() && sameEntity(p, g_modelPed);
    // The game switched the player itself (a mission start, a load): an autosave held meanwhile is dropped, not made
    // then (the game holds its autosaves in missions; free roam asks again within 5 minutes). Ops 0 and 1 still go.
    // Only once the game has given the player another ped: on a frame with none (a load screen) the hold goes on.
    if (g_ownPed.valid() && !changed && p.valid()) {
        dropHeldSaves(4);
        forgetIfReplaced();
    }
    if (!g_ownPed.valid() && !g_holdingSaves) return 0;
    g_holdingSaves = g_ownPed.valid();
    uint32_t waiting = holdGameSaves(g_holdingSaves ? kSaveHoldMs : 0);
    holdPause(g_holdingSaves ? kPauseSaveHoldMs : 0);
    if (!changed || !waiting || waiting == 0xFFFFFFFFu || myVehicle().valid()) return waiting;
    if (gameSaving()) return waiting;  // not while a save is being written, as the game's own lead switch checks
    if (!ENTITY::DOES_ENTITY_EXIST(g_ownPed)) {  // no one to go back to: the save waits until the game gives the player another ped
        static Ped said;
        if (said != g_ownPed) {
            said = g_ownPed;
            logLine("ViceMenu: the game asked to save, but the own character is gone: the save waits until a save is loaded");
            notify("Your own character is gone: load a save");
        }
        return waiting;
    }
    logLine("ViceMenu: the game asked to save while the player is another model: back to the own character first");
    uint64_t key = modelKey(g_modelPed);
    if (backToOwn()) {
        notify("The game is saving: you are your own character until it's done");
        g_modelAgain = key;
        g_againOwn = me();
        g_againSince = g_quietSince = 0;
        g_againSaw = false;
    }
    return waiting;
}

// #72: once the save guardSaves went Back for is written, the same model again. Waits until no save is held, then for
// one seen running to end (2 s quiet), or 15 s with none seen (the game refused it, and ViceHook dropped it).
// shortcut: forgotten on a plugin reload (Insert) in between; keep it in VICEMENU_CHANGED_MODEL if that matters.
void modelAfterSave() {
    if (!g_modelAgain) return;
    if (g_ownPed.valid() || !sameEntity(me(), g_againOwn)) {  // a model chosen by hand, or the game gave another ped
        g_modelAgain = 0;
        return;
    }
    // Still ViceMenu's hold (Change model is in use until this ends), so releasing it here takes no plugin's hold.
    uint32_t held = holdGameSaves(0);
    uint64_t now = vl::ticks();
    if (held && held != 0xFFFFFFFFu) {
        g_againSince = g_quietSince = 0;
        g_againSaw = false;
        return;
    }
    if (!g_againSince) g_againSince = now;
    if (gameSaving()) {
        g_againSaw = true;
        g_quietSince = 0;
        return;
    }
    if (!g_quietSince) g_quietSince = now;
    if (!(g_againSaw ? now - g_quietSince >= 2000 : now - g_againSince >= 15000)) return;
    if (myVehicle().valid() || PED::IS_PED_DEAD_OR_DYING(me(), TRUE)) return;  // Change model wants them on foot
    int kind = -1;
    const SpawnModel* m = findByKey(g_modelAgain, &kind);
    g_modelAgain = 0;
    logLine("ViceMenu: the save is done: the model again");
    if (m && kind == SPAWN_PED) changeModel(*m);
}

void saveVehicle() {
    Vehicle v = myVehicle();
    if (!v.valid()) return notify("Get in a vehicle first");
    int kind = -1;
    uint64_t key = modelKey(v);
    const SpawnModel* m = findByKey(key, &kind);
    if (!m || kind != SPAWN_VEHICLE) return notify("This vehicle is not in the spawn list, so it can't be saved");
    if (g_garage.size() >= kMaxGarage) return notifyf("The garage is full (%d): forget one first", int(kMaxGarage));
    GarageCar c{key, {}, {}};
    for (int i = 0; i < kLookSlots; i++) c.look[i] = sameEntity(v, g_lookVeh) ? g_lookSet[i] : -1;
    c.parts.resize(512);
    int n = getVehicleParts(v, c.parts.data(), static_cast<int>(c.parts.size()));
    if (n > static_cast<int>(c.parts.size())) c.parts.resize(n), n = getVehicleParts(v, c.parts.data(), n);
    c.parts.resize(n > 0 && n <= static_cast<int>(c.parts.size()) ? n : 0);
    g_garage.push_back(c);
    notifyf("Saved %s with %d parts", m->label(), static_cast<int>(c.parts.size()));
}

Entity spawnSaved(const GarageCar& c) {
    int kind = -1;
    const SpawnModel* m = findByKey(c.key, &kind);
    if (!m) return Entity{};
    Entity e = spawnModel(SPAWN_VEHICLE, *m);
    if (!e.valid()) return e;
    for (int i = 0; i < kLookSlots; i++)
        if (c.look[i] >= 0 && c.look[i] < kLooks[i].count) addLook(e, i, c.look[i]);
    for (uint32_t part : c.parts) addVehiclePart(e, part);  // every part it had when saved
    noteVehicle(e);
    std::copy(std::begin(c.look), std::end(c.look), std::begin(g_lookSet));
    return e;
}

// M15. Health regeneration: the game's multiplier for the player (the menu keeps it; Normal is 1).
const float kRegen[] = {1.f, 0.f, 2.f, 5.f, 10.f};
const char* kRegenNames[] = {"Normal", "Off", "x2", "x5", "x10"};
// The game gives the player no health back by itself on this build: none in 15 s from 105, 120 or 150 of 170, with the
// player's or the ped's multiplier at x10 (2026-12-17). So x2, x5 and x10 are the menu's own: that many health points
// a second, while alive. The game's multiplier is still set, for a build where it works.
int g_regenNow = -1;  // the choice in force: setRegen's, else the saved one
float g_regenCarry = 0.f;
uint64_t g_lastRegen = 0;
void setRegen(int i) {
    g_regenNow = i;
    PLAYER::SET_PLAYER_HEALTH_RECHARGE_MULTIPLIER(PLAYER::GET_PLAYER_INDEX(), kRegen[i]);
}
void tickRegen() {
    const uint64_t now = vl::ticks();
    const float dt = g_lastRegen ? (now - g_lastRegen) / 1000.f : 0.f;
    g_lastRegen = now;
    const int i = g_regenNow >= 0 ? g_regenNow : S.regen;
    const Ped p = me();
    if (i < 2 || !p.valid() || ENTITY::IS_ENTITY_DEAD(p)) return void(g_regenCarry = 0.f);
    const int h = ENTITY::GET_ENTITY_HEALTH(p), max = ENTITY::GET_ENTITY_MAX_HEALTH(p, FALSE);
    const int to = vm::regenStep(g_regenCarry, kRegen[i], dt, h, max);
    if (to != h) ENTITY::SET_ENTITY_HEALTH(p, to, Ped{}, FALSE, FALSE);
}
// Focus: the leads' special ability 0 (read 11 of 100 in game at the start of a save); charged to full.
void fillFocus() { PLAYER::VI_CHARGE_SPECIAL_ABILITY(me(), 0, 100.f, TRUE, FALSE); }
float focusAmount() { return PLAYER::VI_GET_PLAYER_SPECIAL_ABILITY_AMOUNT(me(), 0); }

// Story cash is an inventory item, currency_cash, not a ped value; the wallet is the player's own inventory's.
// The game keeps a copy of each amount in its stats (the save editor's research/pso/findings/money.md). A stat id is two
// 64-bit cells, the stat's hash and its scope: Jason 25350e5c, Lucia b3634b85 (read in game 2026-12-17; the other
// layouts tried are not valid ids). The stash is a stack in inventory 0xC0000002 too, but that inventory's count of
// the item reads 0, so the stat is used.
const uint32_t kJason = 0x25350e5c, kLucia = 0xb3634b85;
int64_t statInt(uint32_t stat, uint32_t scope, bool* ok = nullptr) {
    alignas(16) uint64_t id[4] = {stat, scope};
    alignas(16) int64_t out[2] = {};
    const bool got = STATS::STAT_ID_GET_INT(reinterpret_cast<Any>(id), reinterpret_cast<Any>(out)) != FALSE;
    if (ok) *ok = got;
    return got ? static_cast<int32_t>(out[0]) : 0;
}
int64_t stashBalance() { return statInt(0xb2b08393, kJason); }     // Jason's home stash
int64_t checkingBalance() { return statInt(0xf910bc27, kLucia); }  // BuckMe checking
int64_t savingsBalance() { return statInt(0x76ec53b8, kLucia); }   // Family Savings
// Jason and Lucia's relationship, the game's "Running on Empty (1/4)" to "Hot Together (4/4)": the native the story
// reads for it at Protective Custody's deal (the save editor's research/pso/findings/wf2.md)
int relationshipLevel() { return static_cast<int>(PLAYER::_0x1042FF45EADB37E1()); }
int64_t cashBalance() {
    int inv = INVENTORY::_INVENTORY_GET_INVENTORY_ID_FROM_PED(me());
    return INVENTORY::_INVENTORY_GET_INVENTORY_ITEM_COUNT_WITH_ITEMID(inv, 0x7C407083, TRUE);
}

// Set at once and kept: the setter's path with both flags (tried in game 2026-12-16: with only the first flag, most
// types did not take).
void setWeatherName(const char* name) { MISC::SET_WEATHER_TYPE(joaat(name), TRUE, TRUE, TRUE, 0.0f, TRUE, FALSE); }
void setWeather(int i) { setWeatherName(kWeathers[i]); }


// Thermal vision: a native with no name in the native list, found as the setter of what GET_USINGSEETHROUGH reads
// (game+0x3C236B0 in 1.0.2.1, called by one native's handler). Night vision's setter (0x2F40D851A5AE175E) starts an
// effect stack, 0xBA6F5E18, that is not in the game's animpostfx_stacks: on 1.0.2.1 it shows nothing, so it is left out.
// Night vision: the game's own night-vision look, its time-cycle preset EquipmentNightVision (the setter of the
// effect that GET_USINGNIGHTVISION reads starts an effect this build's data doesn't have).
void setNightVision(bool on) {
    if (on) GRAPHICS::SET_TRANSITION_TIMECYCLE_MODIFIER(static_cast<int>(joaat("EquipmentNightVision")), 0.f);
    else GRAPHICS::CLEAR_TIMECYCLE_MODIFIER();
}
void setThermalVision(bool on) { vh::invoke<void>(0xC9A1158E603136A2ull, on ? TRUE : FALSE); }


// ---------------------------------------------------------------------------
// Held features: re-applied while on
// ---------------------------------------------------------------------------
uint64_t g_lastSlow;

void tickNoclip() {
    Entity e = mover();
    ENTITY::FREEZE_ENTITY_POSITION(e, TRUE);
    ENTITY::SET_ENTITY_COLLISION(e, FALSE, FALSE, FALSE);
    Vector3 p = ENTITY::GET_ENTITY_COORDS(e, FALSE);
    Vector3 c = CAM::GET_GAMEPLAY_CAM_COORD();
    // The camera looks at the player, so camera -> player is the view direction
    // (no need to know whether camera angles are degrees or radians here).
    float dx = p.x - c.x, dy = p.y - c.y, dz = p.z - c.z;
    float len = sqrtf(dx * dx + dy * dy + dz * dz);
    if (len < 0.01f) return;
    dx /= len, dy /= len, dz /= len;
    float speed = (keyDown(VK_SHIFT) ? 60.f : 15.f) * MISC::GET_FRAME_TIME();
    float f = (keyDown('W') ? 1.f : 0.f) - (keyDown('S') ? 1.f : 0.f);
    float u = (keyDown(VK_SPACE) ? 1.f : 0.f) - (keyDown(VK_CONTROL) ? 1.f : 0.f);
    if (f == 0 && u == 0) return;
    teleport(e, vec(p.x + dx * f * speed, p.y + dy * f * speed, p.z + dz * f * speed + u * speed));
}

void stopNoclip() {
    Entity e = mover();
    ENTITY::FREEZE_ENTITY_POSITION(e, FALSE);
    ENTITY::SET_ENTITY_COLLISION(e, TRUE, TRUE, FALSE);
}

bool g_jumpBoosted;
void tickSuperJump(Ped p) {
    bool jumping = PED::IS_PED_JUMPING(p);
    if (jumping && !g_jumpBoosted) launch(p, 8.f, 16.f);
    g_jumpBoosted = jumping;
}

// Explosive bullets / one-shot kills: act on what the player aims at while shooting.
// M16: gun modes, what a shot does to what the player aims at. Never the player itself.
const char* kGunModes[] = {"Normal", "Delete", "Push", "Freeze", "Set on fire", "Teleport to"};
// The way the camera points now. The game gives the camera's rotation in radians.
Dir cameraWay() {
    const Vector3 r = CAM::GET_GAMEPLAY_CAM_ROT(2);
    return cameraDirection(r.x, r.z);
}
// Gun mode Push: one hard push along DIR, and a little up.
void pushAlong(Entity target, Dir dir) {
    // a car took the push a ped takes and moved under a metre (M29 run, 2026-12-17): four times as hard for one
    const float k = ENTITY::IS_ENTITY_A_VEHICLE(target) ? 240.f : 60.f;
    ENTITY::APPLY_FORCE_TO_ENTITY_CENTER_OF_MASS(target, 1, vec(dir.x * k, dir.y * k, k / 4.f + dir.z * k), FALSE, FALSE, TRUE, FALSE);
}
bool applyGunMode(int mode, Entity target) {
    if (!target.valid() || !ENTITY::DOES_ENTITY_EXIST(target) || sameEntity(target, me()) || sameEntity(target, myVehicle())) return false;
    switch (mode) {
    case 1: {
        alignas(16) Entity t = target;
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(t, TRUE, TRUE);
        ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&t));
        return true;
    }
    case 2: pushAlong(target, cameraWay()); return true;
    case 3: ENTITY::FREEZE_ENTITY_POSITION(target, TRUE); return true;
    case 4: FIRE::START_ENTITY_FIRE(target, 1.f, 0, 0); return true;
    case 5: {
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(target, FALSE);
        teleport(mover(), vec(at.x, at.y, at.z + 2.f));
        return true;
    }
    }
    return false;
}

void tickAimedShots(Ped p) {
    if (!PED::IS_PED_SHOOTING(p)) return;
    alignas(16) Entity target;
    if (!PLAYER::GET_ENTITY_PLAYER_IS_FREE_AIMING_AT(PLAYER::GET_PLAYER_INDEX(), reinterpret_cast<Any>(&target)) ||
        !target.valid())
        return;
    if (S.oneShot && ENTITY::IS_ENTITY_A_PED(target)) ENTITY::SET_ENTITY_HEALTH(target, 0, p, FALSE, FALSE);
    if (S.explosiveAmmo) FIRE::ADD_EXPLOSION(ENTITY::GET_ENTITY_COORDS(target, FALSE), 2, 1.0f, TRUE, FALSE, 0.5f);
    if (S.gunMode) applyGunMode(S.gunMode, target);
}

// Walk on water: nine invisible 5 x 5 m level-design blocks (prop_am_code_block_5x5) lie in a 3 x 3 grid around the
// player at the calm water level. Only blocks the player is not on are moved: moving the one underfoot made the game
// take it for ground moving at ~90 m/s and threw the player forward (tested 2026-12-12, VODKA).
namespace water {
const uint64_t kBlock = 0x14FA14D4021F0FF4ull;
const float kCell = 4.5f;           // a bit under 5 m, so neighbouring blocks overlap
const float kPedAboveFeet = 1.0f;   // a ped's position is about 1 m above its feet
const float kParkedBelow = 50.f;    // where the blocks wait while the player is not on water
struct Block { Entity e; int cx = 0, cy = 0; bool placed = false; };
Block g_blocks[9];
float g_top = 0.5f;                 // a block's top above its origin: GET_MODEL_DIMENSIONS reads 0, so it is
bool g_topMeasured;                 // measured once while standing still on one (0.48-0.56 seen)
float g_level;                      // the calm water level the grid lies at
bool g_on;
uint64_t g_retryAt;

// The water height without waves; the native writes a float through its pointer (checked live 2026-12-12).
bool calmWater(Vector3 at, float* h) {
    alignas(16) uint64_t buf[2] = {};  // aligned, as groundZ's buffers
    BOOL found = WATER::GET_WATER_HEIGHT_NO_WAVES(at, reinterpret_cast<Any>(buf));
    memcpy(h, buf, sizeof(float));
    return found != FALSE;
}
int cellOf(float c) { return static_cast<int>(std::floor(c / kCell + 0.5f)); }
bool exists(const Block& b) { return b.e.valid() && ENTITY::DOES_ENTITY_EXIST(b.e); }
void moveTo(Block& b, float x, float y, float z) { ENTITY::SET_ENTITY_COORDS_NO_OFFSET(b.e, vec(x, y, z), FALSE, FALSE, FALSE, 0.f); }
void putInCell(Block& b, int cx, int cy) {
    b.cx = cx, b.cy = cy, b.placed = true;
    moveTo(b, cx * kCell, cy * kCell, g_level - g_top);
}

// One missing block per frame (each spawn is a game task); after a refusal, again in 30 s.
void spawnMissing(Vector3 at) {
    for (Block& b : g_blocks) {
        if (exists(b)) continue;
        if (vl::ticks() < g_retryAt) return;
        b = Block{};
        if (!spawnObject(kBlock, vec(at.x, at.y, at.z - kParkedBelow), &b.e)) {
            logLine("walk on water: the game refused a block; trying again in 30 s");
            b = Block{};
            g_retryAt = vl::ticks() + 30000;
            return;
        }
        ENTITY::FREEZE_ENTITY_POSITION(b.e, TRUE);
        ENTITY::SET_ENTITY_VISIBLE(b.e, FALSE);
        return;
    }
}

// Fills each empty cell around the player with a block from out of range (never the one underfoot).
void coverAround(int px, int py) {
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
            int cx = px + dx, cy = py + dy;
            bool covered = false;
            for (Block& b : g_blocks) covered |= b.placed && b.cx == cx && b.cy == cy;
            if (covered) continue;
            for (Block& b : g_blocks)
                if (exists(b) && !(b.placed && std::abs(b.cx - px) <= 1 && std::abs(b.cy - py) <= 1)) {
                    putInCell(b, cx, cy);
                    break;
                }
        }
}

void placeAgain() {
    for (Block& b : g_blocks)
        if (b.placed && exists(b)) putInCell(b, b.cx, b.cy);
}

void park(Vector3 at) {
    for (Block& b : g_blocks)
        if (exists(b)) { b.placed = false; moveTo(b, at.x, at.y, at.z - kParkedBelow); }
}

// Switched off: the blocks are deleted (parked, they would stay in the world for the session).
void removeAll() {
    for (Block& b : g_blocks) {
        if (exists(b)) ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&b.e));  // one cell: a pointer to the entity
        b = Block{};
    }
}

// The block's real top, from the feet the first time the player stands still on one: measured mid-step or
// mid-jump it read 0.12 to 1.56 m.
void measureTop(Ped p, Vector3 at) {
    if (g_topMeasured || PED::IS_PED_SWIMMING(p) || PED::IS_PED_FALLING(p) || PED::IS_PED_JUMPING(p) ||
        ENTITY::IS_ENTITY_IN_WATER(p) || ENTITY::GET_ENTITY_SPEED(p) > 0.5f)
        return;
    bool onBlock = false;
    for (Block& b : g_blocks) onBlock |= b.placed && exists(b) && ENTITY::IS_ENTITY_TOUCHING_ENTITY(p, b.e);
    float top = at.z - kPedAboveFeet - (g_level - g_top);
    if (!onBlock || top < 0.2f || top > 1.0f) return;
    g_top = top;
    g_topMeasured = true;
    placeAgain();
}

// Back onto the surface after going through it. Standing on the blocks already reads 0.3 m under the water, so only
// feet 0.8 m under count (0.3 lifted the player every frame).
void liftOut(Ped p, Vector3 at) {
    bool sunk = ENTITY::IS_ENTITY_IN_WATER(p) && at.z - kPedAboveFeet < g_level - 0.8f;
    if (PED::IS_PED_SWIMMING(p) || sunk)
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(p, vec(at.x, at.y, g_level + kPedAboveFeet + 0.05f), FALSE, FALSE, FALSE, 0.f);
}

// Every frame; with on false it deletes the blocks.
void tick(Ped p, bool on) {
    if (!on) {
        removeAll();
        g_on = false;
        return;
    }
    Vector3 at = ENTITY::GET_ENTITY_COORDS(p, FALSE);
    float h = 0.f;
    bool over = on && !PED::IS_PED_IN_ANY_VEHICLE(p, FALSE, FALSE, FALSE) && calmWater(at, &h) &&
                at.z > h - 2.f && at.z < h + 3.f;  // from 2 m under the surface to 3 m over it (room for jumps)
    if (!over) {
        if (g_on) park(at);  // out of the way of boats and swimmers
        g_on = false;
        return;
    }
    if (!g_on || std::fabs(h - g_level) > 0.5f) { g_level = h; placeAgain(); }
    g_on = true;
    spawnMissing(at);
    coverAround(cellOf(at.x), cellOf(at.y));
    measureTop(p, at);
    liftOut(p, at);
}
}  // namespace water

// M17: a flying vehicle. No gravity; W goes the way the camera points (S back), nothing held keeps it where it is.
Vehicle g_flying;
float flyKeys() { return keyDown('W') ? 40.f : keyDown('S') ? -15.f : 0.f; }
void flyAlong(Vehicle v, Dir dir, float speed) { ENTITY::SET_ENTITY_VELOCITY(v, vec(dir.x * speed, dir.y * speed, dir.z * speed)); }
// SPEED in m/s: from the keys, or the self-test's own (it presses none).
void tickFly(float speed = flyKeys()) {
    const Vehicle v = myVehicle();
    if (g_flying.valid() && (!S.fly || !sameEntity(v, g_flying))) {  // off, or out of it: gravity back
        if (ENTITY::DOES_ENTITY_EXIST(g_flying)) VEHICLE::SET_VEHICLE_GRAVITY(g_flying, TRUE);
        g_flying = Vehicle{};
    }
    if (!S.fly || !v.valid()) return;
    g_flying = v;
    VEHICLE::SET_VEHICLE_GRAVITY(v, FALSE);
    flyAlong(v, cameraWay(), speed);
}

// M17: the game drives the player's vehicle: around (wander) or to the waypoint.
// Siren: off, lights only, or lights and sound. SET_VEHICLE_SIREN has no name in the native list: it is the (vehicle,
// bool) native 1B9107B9A2DDFF65, found between SET_VEHICLE_SHOOT_AT_TARGET and SET_VEHICLE_STAYS_FROZEN_WHEN_CLEANED_UP in
// the game's handler order, and the one of the five there that turned a car's siren on in game (2026-12-17).
const char* kSirenNames[] = {"Off", "Lights only", "Lights and sound"};
int g_siren = 0;
bool setSiren(int stage) {
    const Vehicle v = myVehicle();
    if (!v.valid()) return notify("Get in a vehicle first"), false;
    VEHICLE::_0x1B9107B9A2DDFF65(v, stage > 0);
    VEHICLE::SET_VEHICLE_HAS_MUTED_SIRENS(v, stage == 1);
    return true;
}

bool autoDrive(bool on) {
    const Vehicle v = myVehicle();
    if (!on) return TASK::CLEAR_PED_TASKS(me(), TRUE, FALSE), true;
    if (!v.valid()) return notify("Get in a vehicle first"), false;
    TASK::TASK_VEHICLE_DRIVE_WANDER(me(), v, 20.f, 786603, FALSE);  // GTA V's usual style: obey lights, avoid cars
    TASK::SET_DRIVE_TASK_CRUISE_SPEED(me(), 20.f);
    return true;
}
bool driveToWaypoint() {
    const Vehicle v = myVehicle();
    if (!v.valid()) return notify("Get in a vehicle first"), false;
    if (!HUD::IS_WAYPOINT_ACTIVE()) return notify("No waypoint set"), false;
    TASK::TASK_VEHICLE_DRIVE_TO_COORD(me(), v, MAP::_GET_WAYPOINT_COORDS(), 25.f, 0, 0, 0, 10.f, -1.f);
    notify("Driving to the waypoint");
    return true;
}

void tickGuards();  // pages/guards.cpp
void tickHeld() {
    Ped p = me();
    if (!p.valid()) return;
    uint64_t now = vl::ticks();
    // Every frame.
    tickRegen();
    if (S.fastRun) PED::SET_PED_MOVE_RATE_OVERRIDE(p, kRates[S.runRate]);
    if (S.noclip) tickNoclip();
    if (S.traffic != 4) {
        VEHICLE::SET_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(kDensity[S.traffic]);
        VEHICLE::SET_RANDOM_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(kDensity[S.traffic]);
        VEHICLE::SET_PARKED_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(kDensity[S.traffic]);
    }
    if (S.peds != 4) {
        PED::SET_PED_DENSITY_MULTIPLIER_THIS_FRAME(kDensity[S.peds]);
        PED::SET_SCENARIO_PED_DENSITY_MULTIPLIER_THIS_FRAME(kDensity[S.peds]);
    }
    if (S.neverWanted) {
        PLAYER::CLEAR_PLAYER_WANTED_LEVEL(p);
        PLAYER::_SET_DISABLE_PLAYER_WANTED_LEVEL(p, TRUE);
    }
    if (S.fleePeds) PLAYER::SET_ALL_RANDOM_PEDS_FLEE_THIS_FRAME(p);
    if (S.superJump) tickSuperJump(p);
    water::tick(p, S.walkOnWater);
    if (S.explosiveAmmo || S.oneShot || S.gunMode) tickAimedShots(p);
    if (S.power) {
        Vehicle v = myVehicle();
        if (v.valid()) VEHICLE::SET_VEHICLE_CHEAT_POWER_INCREASE(v, kPower[S.power]);
    }
    tickFly();
    tickWaypointTeleport();
    tickGuards();

    // Every 500 ms: the game's scripts set these back now and then.
    if (now - g_lastSlow < 500) return;
    g_lastSlow = now;
    if (S.god) {
        ENTITY::SET_ENTITY_INVINCIBLE(p, TRUE);
        ENTITY::SET_ENTITY_CAN_BE_DAMAGED(p, FALSE);
    }
    if (S.neverWanted) PLAYER::SET_MAX_WANTED_LEVEL(0);
    if (S.policeIgnore) PLAYER::SET_POLICE_IGNORE_PLAYER(p, TRUE);
    if (S.everyoneIgnore) PLAYER::SET_EVERYONE_IGNORE_PLAYER(p, TRUE);
    if (S.noRagdoll) PED::SET_PED_CAN_RAGDOLL(p, FALSE);
    if (S.invisible) ENTITY::SET_ENTITY_VISIBLE(p, FALSE);
    if (S.stamina) PED::_RESTORE_PED_STAMINA(p, 100.f);
    if (S.focus && PLAYER::VI_GET_PLAYER_SPECIAL_ABILITY_AMOUNT(p, 0) < 100.f) fillFocus();
    if (S.freeze) ENTITY::FREEZE_ENTITY_POSITION(p, TRUE);
    if (S.infAmmo) WEAPON::SET_PED_INFINITE_AMMO_CLIP(p, TRUE);
    if (S.seatbelt) PED::SET_PED_CAN_BE_KNOCKED_OFF_VEHICLE(p, 1);
    Vehicle v = myVehicle();
    if (v.valid()) {
        if (S.vehGod) {
            ENTITY::SET_ENTITY_INVINCIBLE(v, TRUE);
            VEHICLE::SET_VEHICLE_CAN_BE_VISIBLY_DAMAGED(v, FALSE);
            VEHICLE::SET_VEHICLE_TYRES_CAN_BURST(v, FALSE);
        }
        if (S.vehAutoRepair) repairVehicle();
        if (S.vehInvisible) ENTITY::SET_ENTITY_VISIBLE(v, FALSE);
    }
    if (S.holdWeather) setWeather(S.weather);
    if (S.noCops) PED::SET_CREATE_RANDOM_COPS(FALSE);
    if (S.noTrains) VEHICLE::SET_RANDOM_TRAINS(FALSE);
    if (S.noBoats) VEHICLE::SET_RANDOM_BOATS(FALSE);
}

// ---------------------------------------------------------------------------
// Lua mods (menu/luahost.h, docs/lua-api.md): what they reach of the game
// ---------------------------------------------------------------------------

struct MenuGame : HookGame {
    MenuGame() : HookGame("ViceMenu") {}
    void notify(const std::string& t) override { notifyText(t, t); }
    bool changeModel(uint64_t key) override {
        int k = -1;
        const SpawnModel* m = findByKey(key, &k);
        if (!m || k != SPAWN_PED) return false;
        // Asked once a run: a mod that tries each frame would keep the question up
        if (g_modelAsked && !modelRiskTaken()) return false;
        return ::changeModel(*m);
    }
    bool backToOwn() override { return ::backToOwn(); }
    // Every part the vehicle has, read from the game; else the ones set through ViceMenu.
    std::vector<uint32_t> parts(Entity v, bool* full) override {
        std::vector<uint32_t> ids = HookGame::parts(v, full);
        if (*full || !v.valid() || !sameEntity(v, g_lookVeh)) return ids;
        for (int i = 0; i < kLookSlots; i++)
            if (g_lookSet[i] >= 0) ids.push_back(kLooks[i].ids[g_lookSet[i]]);
        for (size_t i = 0; i < std::size(kPerf); i++)
            if (g_perfSet[i] >= 0) ids.push_back(kPerf[i].ids[g_perfSet[i]]);
        return ids;
    }
    // Any part of the game's catalogue: put on as the add-a-part native does (addVehiclePart also takes the parts a
    // preset stands for). One of the Looks or Performance lists is also kept for those pages.
    bool addPart(Entity v, uint32_t id) override {
        if (!v.valid()) return false;
        if (addVehiclePart(v, id)) {
            for (int i = 0; i < kLookSlots; i++)
                for (int k = 0; k < kLooks[i].count; k++)
                    if (kLooks[i].ids[k] == id) noteVehicle(v), g_lookSet[i] = k;
            for (size_t i = 0; i < std::size(kPerf); i++)
                for (int k = 0; k < kPerf[i].count; k++)
                    if (kPerf[i].ids[k] == id) noteVehicle(v), g_perfSet[i] = k;
            return true;
        }
        for (int i = 0; i < kLookSlots; i++)
            for (int k = 0; k < kLooks[i].count; k++)
                if (kLooks[i].ids[k] == id) {
                    noteVehicle(v);
                    addLook(v, i, k);
                    g_lookSet[i] = k;
                    return true;
                }
        for (size_t i = 0; i < std::size(kPerf); i++)
            for (int k = 0; k < kPerf[i].count; k++)
                if (kPerf[i].ids[k] == id) {
                    noteVehicle(v);
                    _UNNAMED::_0xF8D9720AB9633C40(v, static_cast<int>(id));
                    g_perfSet[i] = k;
                    return true;
                }
        return false;
    }
    bool removePart(Entity v, uint32_t id) override {
        if (!HookGame::removePart(v, id)) return false;
        if (sameEntity(v, g_lookVeh)) {
            for (int i = 0; i < kLookSlots; i++)
                if (g_lookSet[i] >= 0 && kLooks[i].ids[g_lookSet[i]] == id) g_lookSet[i] = -1;
            for (size_t i = 0; i < std::size(kPerf); i++)
                if (g_perfSet[i] >= 0 && kPerf[i].ids[g_perfSet[i]] == id) g_perfSet[i] = -1;
        }
        return true;
    }
} g_luaGame;
lh::Host g_lua(g_luaGame);
// The Lua mods built into ViceMenu (menu/mods/): each loads unless scripts\ has a folder of its name.
const bool g_builtinsAdded = [] {
    for (auto& b : kBuiltinMods) g_lua.addBuiltin(b.id, b.manifest, b.main);
    return true;
}();
// The fixed page a built-in mod's first page is: Main > Time is the time mod's. -1 for a mod of your own.
int builtinPage(const lh::Mod& m);
bool g_luaReload;  // "Reload Lua mods": done at the top of the next frame, never inside a mod's own callback

// ---------------------------------------------------------------------------
// Menu model
// ---------------------------------------------------------------------------
struct Item {
    std::string label;
    bool* flag = nullptr;                   // toggle
    std::function<void(bool)> onToggle;     // called when a toggle changes
    int* value = nullptr;                   // choice: index into options
    std::vector<std::string> options;
    std::function<void(int)> onChoice;      // called when the choice changes
    std::function<void()> action;           // select
    std::function<void(int)> onStep;        // a stepper: Left / Right call it with -1 / +1
    int page = -1;                          // select opens this page
    uint64_t model = 0;                     // a spawn list entry: its model key (for favourites)
    vm::Preview preview;                    // independent of actions, hotkeys and favourites
    std::string id;                         // the English label: hotkeys name the item by it ("" = no hotkey)
    std::string en;                         // the English label as built, kept when id is cleared: help.h finds it by it
};

struct Page {
    std::string title;
    std::vector<Item> items;
};

std::vector<Page> g_pages;
std::vector<int> g_stack{0};
std::vector<int> g_cursor;
bool g_open;
bool g_rebuildAll;     // the language changed: every page is built again at the next input pass
bool g_offersDirty;    // the Story page's missions on offer: the flow is asked again then
bool g_queryChanged;   // the search text changed: the cursor goes to the first result
std::string g_query;   // the spawn search text
HMODULE g_module;
vm::Workers g_workers;  // the menu's threads: an install, a version check, a save backup

// Builders translate their label; a label that is not in the table (a model name, a number) stays as it is.
Item action(const std::string& l, std::function<void()> f) {
    Item i; i.label = tr(l.c_str()); i.id = i.en = l; i.action = std::move(f); return i;
}
Item toggle(const std::string& l, bool* b, std::function<void(bool)> f = nullptr) {
    Item i; i.label = tr(l.c_str()); i.id = i.en = l; i.flag = b; i.onToggle = std::move(f); return i;
}
// A hotkey id other than the label: "" for items that can't have a hotkey (they open a page, or their page is built
// again with other items), or the English text of a translated label.
Item named(Item i, std::string id) { i.id = std::move(id); return i; }
std::string en(const char* fmt, ...) {
    char b[256];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof(b), fmt, a);
    va_end(a);
    return b;
}
// Any row that does something: a toggle, an action, a choice (the next option), a stepper (one step) or a page link
// (opens the menu there). A spawn model has a spawn action.
bool hotkeyable(const Item& it) { return !it.id.empty() && (it.flag || it.action || it.value || it.onStep || it.page >= 0); }
bool favouritable(const Item& it) { return !it.model && !it.id.empty() && it.page < 0 && (it.flag || it.action || it.value); }
Item choice(const std::string& l, int* v, std::vector<std::string> o, std::function<void(int)> f = nullptr) {
    Item i; i.label = tr(l.c_str()); i.id = i.en = l; i.value = v; i.options = std::move(o); i.onChoice = std::move(f); return i;
}
Item stepper(const std::string& l, std::function<void(int)> f) {
    Item i; i.label = tr(l.c_str()); i.id = i.en = l; i.onStep = std::move(f); return i;
}
// A link's id says it is a page: "Weather (page)", apart from the Weather choice.
Item link(const std::string& l, int page) { Item i; i.label = tr(l.c_str()); i.id = l + " (page)"; i.en = l; i.page = page; return i; }
Item info(const std::string& l) { Item i; i.label = tr(l.c_str()); return i; }  // a line to read: select does nothing
Item spawnItem(const SpawnModel* m, int kind) {
    Item i; i.label = m->label(); i.id = m->name; i.model = m->key;
    if (kind == SPAWN_VEHICLE) i.preview = {vm::Preview::Vehicle, m->key, m->name};
    if (kind == SPAWN_OBJECT) i.preview = {vm::Preview::Prop, m->key, m->name};
    if (kind == SPAWN_PED) i.preview = vm::native::animal(m->key, m->name);
    i.action = [m, kind] { spawnModel(kind, *m); };
    return i;
}

std::vector<std::string> names(const char* const* a, size_t n) {
    std::vector<std::string> o;
    for (size_t k = 0; k < n; k++) o.push_back(tr(a[k]));
    return o;
}
template <size_t N> std::vector<std::string> floats(const float (&a)[N], const char* fmt) {
    std::vector<std::string> o;
    for (float f : a) { char b[16]; snprintf(b, sizeof(b), fmt, f); o.push_back(b); }
    return o;
}

enum { MAIN, PLAYER_P, WEAPONS_P, VEHICLE_P, TELEPORT_P, TIME_P, WEATHER_P, WORLD_P, MISC_P, SPAWN_P, LOOKS_P,
       SEARCH_P, FAV_P, RECENT_P, GARAGE_P, FORGET_P, STORY_P, OFFER_P, ARM_P, KEYS_P, HOTKEYS_P, ABOUT_P, ASK_P,
       LANDMARKS_P, PLACES_P, PLACES_FORGET_P, NAME_P, PROPS_P, PROPEDIT_P, SETS_P, PERF_P, MODS_P, PLUGINS_P, PROFILES_P, MODLIST_P, MODZIP_P,
       LOOKS_SAVED_P, LOOKS_FORGET_P, ANIMAL_P, PLACES_NEAR_P, INTERIORS_P, LOADOUTS_P, LOADOUTS_FORGET_P, KEYSINUSE_P, UPDATES_P,
       SAVES_P, SAVES_ASK_P, MODEL_ASK_P, kFixedPages };

int addPage(Page p) {
    g_pages.push_back(std::move(p));
    return static_cast<int>(g_pages.size()) - 1;
}

// One page per spawn group, one per shelf linking to them.
int shelfPage(const SpawnShelf& s, int kind) {
    Page shelf{s.title, {}};
    for (int g = 0; g < s.count; g++) {
        Page group{s.groups[g].title, {}};
        for (int i = 0; i < s.groups[g].count; i++) group.items.push_back(spawnItem(&s.groups[g].models[i], kind));
        shelf.items.push_back(link(s.groups[g].title, addPage(std::move(group))));
    }
    return addPage(std::move(shelf));
}

// A model to become, on Change model. No hotkey id and no favourite: the Spawn items have those.
Item lookItem(const SpawnModel* m) {
    Item it;
    it.label = m->label();
    it.action = [m] { changeModel(*m); };
    it.preview = vm::native::animal(m->key, m->name);
    return it;
}

// A page of add-on models and its row on SHELF, there while the game has any (B73). buildAddonPages fills it.
struct AddonPage {
    const char* title;
    lh::ModelKind kind;
    Item (*item)(const SpawnModel*);
    const char* id = nullptr;                // the row's hotkey id, when another row has the same title
    int shelf = 0, row = 0, page = 0;        // ROW: the row's place on SHELF
    std::vector<const SpawnModel*> models;  // as last shown
};
AddonPage g_addonPages[] = {
    {"Add-on cars", lh::VEHICLE, [](const SpawnModel* m) { return spawnItem(m, SPAWN_VEHICLE); }},
    {"Add-on peds", lh::PED, [](const SpawnModel* m) { return spawnItem(m, SPAWN_PED); }},
    {"Add-on peds", lh::PED, lookItem, "Change model: Add-on peds (page)"},
};
// Gives P its page and its place at ROW of SHELF.
void addAddonPage(AddonPage& p, int shelf, int row) {
    // never without a row: the pages may be built again with someone on this one after its models are gone
    p.shelf = shelf, p.row = row, p.page = addPage({tr(p.title), {info("Nothing found")}});
}

#include "pages/model.cpp"
#include "pages/animations.cpp"
#include "pages/loadouts.cpp"
#include "pages/guards.cpp"

#include "pages/places.cpp"

#include "pages/dynamic.cpp"

std::vector<std::string> rowLines(const std::string& text);  // below, beside fitLines
// TEXT as rows that fit the menu's width, for a line, a reason or an error too long for one.
void addWrapped(Page& p, const std::string& text) {
    for (auto& line : rowLines(text)) p.items.push_back(info(line));
}
#include "pages/keys.cpp"

#include "pages/profiles.cpp"

void buildNearest();  // pages/teleport.cpp
void buildDynamic() {
    buildProfiles();
    buildPlaces();
    buildName();
    buildProps();
    buildSets();
    buildKeys();
    buildHotkeys();
    buildKeysInUse();
    buildUpdates();
    buildAddonPages();
    buildSearch();
    buildKeyPage(FAV_P, "Favourites", g_favs, "No favourites yet: Num * or Y on an option or a spawn list entry adds one");
    // Favourite options first, each working as the row itself; one whose row is gone (a Lua mod removed) is left out
    std::vector<Item> opts;
    for (auto& id : g_favItems)
        for (size_t pi = 0; pi < g_pages.size() && opts.size() < kMaxFavItems; pi++) {
            if (pi == FAV_P || pi == SEARCH_P) continue;
            auto& items = g_pages[pi].items;
            auto it = std::find_if(items.begin(), items.end(), [&](const Item& x) { return favouritable(x) && x.id == id; });
            if (it == items.end()) continue;
            opts.push_back(*it);
            opts.back().label = it->label + "  (" + g_pages[pi].title + ")";
            break;
        }
    Page& fav = g_pages[FAV_P];
    if (!opts.empty() && g_favs.empty()) fav.items.clear();  // not "No favourites yet"
    fav.items.insert(fav.items.begin(), opts.begin(), opts.end());
    buildKeyPage(RECENT_P, "Recently spawned", g_recent, "Nothing spawned yet");
    buildGarage();
    buildSavedLooks();
    buildLoadouts();
    buildNearest();
}

#include "pages/mods.cpp"
#include "pages/saves.cpp"
#include "pages/modlist.cpp"

void reloadLua() {
    int running = g_lua.loadAll(besideMe("scripts"));
    notifyf("Lua mods: %d of %d running", running, static_cast<int>(g_lua.mods().size()));
    g_stack = g_open ? std::vector<int>{MAIN, g_keepModsPage ? MODLIST_P : MODS_P} : std::vector<int>{MAIN};
    g_keepModsPage = false;
}

void clampCursors() {
    g_cursor.resize(g_pages.size(), 0);
    for (size_t p = 0; p < g_pages.size(); p++)
        g_cursor[p] = std::max(0, std::min(g_cursor[p], static_cast<int>(g_pages[p].items.size()) - 1));
}


// The pages, one file each (menu/pages/), in the order build() calls them.
#include "pages/main.cpp"
#include "pages/player.cpp"
#include "pages/weapons.cpp"
#include "pages/vehicle.cpp"
#include "pages/teleport.cpp"
#include "pages/weather.cpp"
#include "pages/world.cpp"
#include "pages/misc.cpp"
#include "pages/spawn.cpp"

void build() {
    g_pages.assign(kFixedPages, Page{});
    g_modListSlots.clear();
    buildMainPage();
    buildPlayerPage();
    buildWeaponsPage();
    buildVehiclePage();
    buildTeleportPage();
    buildPerfPage();
    // TIME_P: the built-in time mod's page (menu/mods/time), filled by buildMods
    buildWeatherPage();
    buildWorldPage();
    buildMiscPage();
    buildSpawnPage();
    buildLooksPage();
    if (!g_pages[OFFER_P].items.size()) g_pages[OFFER_P] = {tr("Missions on offer"), {info("Open it from the Story page")}};
    buildStory();
    buildAbout();
    buildAsk();
    buildDynamic();
    g_modSlots.clear();
    for (auto& m : g_lua.mods())
        for (auto& p : m->pages) p.menu = -1;
    buildMods();
    buildSavesAsk();
    buildModelAsk();
    buildSaves();
    buildModList();
    g_pluginSlot.clear(), g_pluginSlotsFree.clear();
    buildPlugins();
    g_cursor.assign(g_pages.size(), 0);
}

// The language changed: build every page again, keeping where the menu is. Interiors and its pages are only made when it
// is opened, so from there the menu goes back to the page before it.
void rebuildAll() {
    std::vector<int> stack = g_stack, cursor = g_cursor;
    pickLanguage();
    build();
    if (cursor.size() == g_cursor.size()) g_cursor = cursor;
    std::vector<size_t> rows;
    for (const Page& p : g_pages) rows.push_back(p.items.size());
    g_stack = vm::pagesKept(stack, rows);
    clampCursors();
}

// ---------------------------------------------------------------------------
// ViceMenu.ini beside ViceMenu.so: read at start, written (temp file, then renamed) within 2 s of a change
// ---------------------------------------------------------------------------
// FILE in the plugins folder beside ViceMenu.so. ViceMenu runs from a copy in ViceHook's data folder, so its own path
// doesn't say where that is: the plugins folder beside ViceHook.log does
std::string besideMe(const char* file) {
    static const std::string dir = vl::pluginsFolder();
    return dir + file;
}

// FILE in ViceHook's own folder, where ViceHook.log and ViceHook.ini are
std::string besideHook(const char* file) {
    static const std::string dir = [] {
        const std::string plugins = vl::pluginsFolder();  // <ViceHook>/plugins/
        const size_t slash = plugins.size() > 1 ? plugins.rfind('/', plugins.size() - 2) : std::string::npos;
        return slash == std::string::npos ? std::string() : plugins.substr(0, slash + 1);
    }();
    return dir + file;
}

struct Saved { const char* key; bool* b; int* i; int n; };
std::vector<Saved> savedFields() {  // freeze and no-clip always start off
    return {
        {"god", &S.god}, {"neverWanted", &S.neverWanted}, {"policeIgnore", &S.policeIgnore},
        {"everyoneIgnore", &S.everyoneIgnore}, {"noRagdoll", &S.noRagdoll}, {"invisible", &S.invisible},
        {"stamina", &S.stamina}, {"focus", &S.focus}, {"regen", nullptr, &S.regen, int(std::size(kRegen))}, {"gunMode", nullptr, &S.gunMode, int(std::size(kGunModes))}, {"fastRun", &S.fastRun}, {"runRate", nullptr, &S.runRate, int(std::size(kRates))},
        {"superJump", &S.superJump}, {"walkOnWater", &S.walkOnWater}, {"wanted", nullptr, &S.wanted, 6},
        {"explosiveAmmo", &S.explosiveAmmo}, {"oneShot", &S.oneShot}, {"infAmmo", &S.infAmmo},
        {"vehGod", &S.vehGod}, {"vehAutoRepair", &S.vehAutoRepair}, {"power", nullptr, &S.power, int(std::size(kPower))},
        {"seatbelt", &S.seatbelt}, {"vehInvisible", &S.vehInvisible}, {"enterSpawned", &S.enterSpawned},
        {"weather", nullptr, &S.weather, int(std::size(kWeathers))}, {"holdWeather", &S.holdWeather},
        {"rain", nullptr, &g_rain, int(std::size(kRain))}, {"wind", nullptr, &g_wind, int(std::size(kWind))},
        {"accent", nullptr, &S.accent, vm::kPresetCount}, {"layout", nullptr, &S.layout, vm::kLayoutCount},
        {"traffic", nullptr, &S.traffic, int(std::size(kDensity))}, {"peds", nullptr, &S.peds, int(std::size(kDensity))},
        {"noCops", &S.noCops}, {"noTrains", &S.noTrains}, {"noBoats", &S.noBoats}, {"fleePeds", &S.fleePeds},
        {"gravityLevel", nullptr, &S.gravity, int(std::size(kGravity))},  // "gravity" up to 0.36.0, when it did nothing: an old one stays unread
        {"showCoords", &S.showCoords}, {"showSpeed", &S.showSpeed}, {"saveWarning", &S.saveWarning},
    };
}
// The built-in languages, then ViceMenu-lang/*.txt beside ViceMenu.so (one with a built-in code replaces it). Once:
// tr's answers point into these, so they stay put while ViceMenu runs.
void loadLanguages() {
    static bool done;
    if (done) return;
    done = true;
    g_lang = nullptr;
    g_langs.clear();
    auto add = [](vm::Language&& l) {
        for (auto& had : g_langs)
            if (strcasecmp(had.code.c_str(), l.code.c_str()) == 0) return void(had = std::move(l));
        g_langs.push_back(std::move(l));
    };
    for (const char* const* f = kShippedLangs; *f; f++) {
        vm::Language l;
        if (vm::parseLanguage(*f, l)) add(std::move(l));
    }
    const std::string dir = besideMe("ViceMenu-lang");
    for (const vl::Entry& file : vl::list(dir)) {
        if (file.dir || !vl::hasExt(file.name, ".txt")) continue;
        std::string text;
        if (FILE* f = fopen((dir + "/" + file.name).c_str(), "rb")) {
            char b[4096];
            for (size_t got; (got = fread(b, 1, sizeof(b), f)) > 0;) text.append(b, got);
            fclose(f);
        }
        vm::Language l;
        int bad = 0;
        char d[300];
        if (vm::parseLanguage(text, l, &bad)) {
            snprintf(d, sizeof(d), "ViceMenu: language %s (%s) from ViceMenu-lang/%s, %zu texts, %d bad lines", l.name.c_str(),
                     l.code.c_str(), file.name.c_str(), l.text.size(), bad);
            add(std::move(l));
        } else {
            snprintf(d, sizeof(d), "ViceMenu: ViceMenu-lang/%s has no \"# language:\" or \"# code:\" line: not read",
                     file.name.c_str());
        }
        logLine(d);
    }
}
std::string languageIni() { return g_langChoice == 0 ? "auto" : g_langChoice == 1 ? "en" : g_langs[g_langChoice - 2].code; }

std::string joinKeys(const std::vector<uint64_t>& keys) {
    std::string s;
    for (uint64_t k : keys) s += (s.empty() ? "" : ",") + vm::hex64(k);
    return s;
}

vm::LuaMemory g_luaMemory;

std::string settingsText() {
    vm::Ini ini;
    ini.set("menu", "language", languageIni());
    for (auto& f : savedFields()) ini.set("menu", f.key, f.b ? (*f.b ? "1" : "0") : std::to_string(*f.i));
    vm::writePlaces(ini, g_places);
    vm::writeLoadouts(ini, g_loadouts);
    g_bind.write(ini);
    ini.set("spawn", "favourites", joinKeys(g_favs));
    if (!g_favItems.empty()) ini.set("favourites", "items", vm::joinNames(g_favItems));
    ini.set("spawn", "recent", joinKeys(g_recent));
    if (!g_savedLooks.empty()) ini.set("looks", "saved", joinKeys(g_savedLooks));
    vm::writeProfiles(ini, g_profiles);
    if (!g_luaOff.empty()) ini.set("mods", "off", vm::joinNames(g_luaOff));
    if (!g_savesTold.empty()) ini.set("saves", "told", g_savesTold);
    g_luaMemory.write(ini);
    for (size_t i = 0; i < g_garage.size(); i++) {
        std::string v = vm::hex64(g_garage[i].key);
        for (int l : g_garage[i].look) v += " " + std::to_string(l);
        if (!g_garage[i].parts.empty()) {  // " | <part>,<part>..." in hex: every part it had
            v += " |";
            char b[12];
            for (size_t k = 0; k < g_garage[i].parts.size(); k++) snprintf(b, sizeof(b), "%s%X", k ? "," : " ", g_garage[i].parts[k]), v += b;
        }
        ini.set("garage", "car" + std::to_string(i + 1), v);
    }
    return "; ViceMenu's settings, written by ViceMenu (README: \"Settings\"). A line it can't read keeps its default.\n" +
           ini.text();
}

std::string g_lastSaved;  // what the file holds now
int g_iniBad;             // values in it ViceMenu could not read

constexpr size_t kMaxIni = 8u << 20;
vm::FirstRead g_firstRead;  // nothing is saved before it knows what the file holds
uint64_t g_nextFirstRead;

bool readSettingsFile(std::string* text) {
    std::string why;
    return vm::readWhole(besideMe("ViceMenu.ini"), text, kMaxIni, 1, &why) == vm::FileRead::Read;
}

// The settings from TEXT, the whole of ViceMenu.ini as read (at start, and again when it changed on disk).
void applySettings(const std::string& text) {
    g_lastSaved = text;
    vm::Ini ini = vm::Ini::parse(text);
    int bad = ini.bad;
    auto badIf = [&](const std::string* v, bool ok) { if (v && !ok) bad++; };
    loadLanguages();
    if (const std::string* v = ini.get("menu", "language")) {
        int found = strcasecmp(v->c_str(), "auto") == 0 ? 0 : strcasecmp(v->c_str(), "en") == 0 ? 1 : -1;
        for (size_t i = 0; i < g_langs.size(); i++)
            if (strcasecmp(v->c_str(), g_langs[i].code.c_str()) == 0) found = static_cast<int>(i) + 2;
        badIf(v, found >= 0);
        if (found >= 0) g_langChoice = found;
    }
    g_luaMemory.read(ini, &bad);
    g_lua.setMemoryCap(static_cast<size_t>(g_luaMemory.mb) << 20);
    syncUpdateAnswer();  // before any save drops ViceMenu.ini's old checkUpdates: ViceHook takes it over on the first ask
    for (auto& f : savedFields()) {
        const std::string* v = ini.get("menu", f.key);
        if (f.b) {
            badIf(v, vm::boolOr(v, true) == vm::boolOr(v, false));
            *f.b = vm::boolOr(v, *f.b);
        } else {
            badIf(v, vm::choiceOr(v, f.n, -1) >= 0);
            *f.i = vm::choiceOr(v, f.n, *f.i);
        }
    }
    g_places = vm::readPlaces(ini, &bad);  // [teleports], or a 0.7 ini's [positions] p1..p3
    g_loadouts = vm::readLoadouts(ini, &bad);
    g_bind.read(ini, &bad);
    for (auto& h : g_bind.hot) h.id = vm::upgradeHotkeyId(h.id);  // 0.7's "Go to position 1" is now Position 1's
    g_favs = vm::keyList(ini.get("spawn", "favourites"), kMaxFavs);
    g_favItems = vm::splitNames(ini.get("favourites", "items"), kMaxFavItems);
    g_savedLooks = vm::keyList(ini.get("looks", "saved"), kMaxLooks);
    g_recent = vm::keyList(ini.get("spawn", "recent"), kMaxRecent);
    g_profiles = vm::readProfiles(ini, &bad);
    g_luaOff = vm::splitNames(ini.get("mods", "off"), 64);
    const std::string* told = ini.get("saves", "told");
    g_savesTold = told ? *told : "";
    g_lua.setOff(g_luaOff);
    g_lua.setAside(modAsideWhy);
    // Up to 0.11 the Time page's three settings were [menu] lines; the time mod keeps them in its store.json now.
    // Moved once, while that file doesn't exist yet: the next save leaves the old lines out.
    const std::string *frozen = ini.get("menu", "clockFrozen"), *sync = ini.get("menu", "clockSync"),
                      *scale = ini.get("menu", "timeScale");
    const std::string timeStore = besideMe("scripts/time/store.json");
    if ((frozen || sync || scale) && !vl::exists(timeStore)) {
        mkdir(besideMe("scripts").c_str(), 0755);
        mkdir(besideMe("scripts/time").c_str(), 0755);
        const int speed = vm::choiceOr(scale, 4, 0) + 1;  // the mod counts its options from 1
        if (FILE* f = fopen(timeStore.c_str(), "wb")) {
            fprintf(f, "{\"frozen\":%s,\"sync\":%s,\"speed\":%d}", vm::boolOr(frozen, false) ? "true" : "false",
                    vm::boolOr(sync, false) ? "true" : "false", speed);
            fclose(f);
        }
    }
    std::vector<GarageCar> garage;  // the file's whole list replaces the one in memory
    for (size_t i = 1; i <= kMaxGarage; i++) {
        const std::string* v = ini.get("garage", "car" + std::to_string(i));
        if (!v) continue;
        GarageCar c{};
        size_t sp = v->find(' ');
        bool ok = vm::parseU64(v->substr(0, sp), &c.key);
        std::string rest = sp == std::string::npos ? "" : v->substr(sp + 1);
        if (const size_t bar = rest.find(" | "); bar != std::string::npos) {  // every part it had, in hex
            for (size_t at = bar + 3; at < rest.size();) {
                const size_t end = std::min(rest.find(',', at), rest.size());
                const std::string hex = rest.substr(at, end - at);
                char* stop = nullptr;
                const unsigned long part = strtoul(hex.c_str(), &stop, 16);
                if (!hex.empty() && !*stop && c.parts.size() < 2048) c.parts.push_back(static_cast<uint32_t>(part));
                at = end + 1;
            }
            rest.resize(bar);
        }
        for (int s = 0, at = 0; s < kLookSlots; s++) {  // a missing or bad look is "not set"
            int n = 0, used = 0;
            c.look[s] = -1;
            if (sscanf(rest.c_str() + at, "%d%n", &n, &used) == 1) {
                at += used;
                if (n >= 0 && n < kLooks[s].count) c.look[s] = n;
            }
        }
        badIf(v, ok);
        if (ok) garage.push_back(c);
    }
    g_garage = garage;
    g_iniBad = bad;
}

// At start. No file is a first start: every default. One that is there but can't be read is tried for 3 s, with the
// game running on; after that ViceMenu starts with the defaults and lateSettings() keeps trying.
void loadSettings() {
    std::string text, why;
    for (int i = 0; i < 30 && !g_firstRead.known; i++) {
        if (i) WAIT(100);
        if (g_firstRead.look(besideMe("ViceMenu.ini"), &text, kMaxIni, &why)) applySettings(text);
    }
    if (g_firstRead.tell())
        logLine(("ViceMenu: ViceMenu.ini could not be read (" + why +
                 "): the settings are at their defaults, and none are saved until it can be read").c_str());
}

uint64_t g_nextSave;
bool g_saveFailed;

void saveSettings(bool now) {
    if (!g_firstRead.known) return;  // it would write the defaults over settings not read yet
    if (!now && vl::ticks() < g_nextSave) return;
    g_nextSave = vl::ticks() + 2000;
    std::string t = settingsText();
    if (t == g_lastSaved) return;
    const bool ok = vm::writeWhole(besideMe("ViceMenu.ini"), t, 1);
    g_lastSaved = t;  // also after a failure: don't try again on every pass; the next change tries again
    if (ok) return;
    if (!g_saveFailed) logLine("ViceMenu: ViceMenu.ini could not be written; settings are not kept");
    g_saveFailed = true;
}

// Runs CHANGE, then acts on every toggle and choice it changed as if it had been set in the menu (onToggle, onChoice):
// the file read again, or a profile used.
void actOnChanges(const std::function<void()>& change) {
    std::vector<std::pair<const Item*, int>> before;
    for (const Page& p : g_pages)
        for (const Item& it : p.items) {
            if (it.flag && it.onToggle) before.emplace_back(&it, *it.flag ? 1 : 0);
            else if (it.value && it.onChoice) before.emplace_back(&it, *it.value);
        }
    change();
    for (auto& [it, was] : before) {
        if (it->flag && (*it->flag ? 1 : 0) != was) it->onToggle(*it->flag);
        else if (it->value && *it->value != was) it->onChoice(*it->value);
    }
    g_dirtyPages = true;
}

// Every saved setting as [menu] writes it, and back (a key not in VALUES keeps its value), acted on at once.
std::map<std::string, std::string> fieldValues() {
    std::map<std::string, std::string> v;
    for (auto& f : savedFields()) v[f.key] = f.b ? (*f.b ? "1" : "0") : std::to_string(*f.i);
    return v;
}
void setFields(const std::map<std::string, std::string>& values) {
    actOnChanges([&] {
        for (auto& f : savedFields()) {
            auto it = values.find(f.key);
            if (it == values.end()) continue;
            if (f.b) *f.b = vm::boolOr(&it->second, *f.b);
            else *f.i = vm::choiceOr(&it->second, f.n, *f.i);
        }
    });
}
void useProfile(const std::string& name) {
    for (const vm::Profile& p : g_profiles)
        if (p.name == name) return setFields(p.values), notifyf("Profile %s in use", name.c_str());
    notifyf("No profile %s", name.c_str());
}
void settingsOff() {  // every saved toggle off; choices stay
    actOnChanges([] {
        for (auto& f : savedFields())
            if (f.b) *f.b = false;
    });
}
void settingsReset() {  // every saved setting as a first start has it
    const auto keep = S;
    const int rain = g_rain, wind = g_wind;
    S = decltype(S){};
    g_rain = g_wind = 0;
    const auto defaults = fieldValues();
    S = keep, g_rain = rain, g_wind = wind;
    setFields(defaults);
}

// ViceMenu.ini changed by something else while the game runs (a mod manager, or by hand): read it again and act on
// what changed, as if it had been set in the menu. Looked at twice a second; a file ViceMenu wrote itself is skipped.
uint64_t g_nextWatch;
vm::FileWatch g_watch;

// ViceMenu.ini could not be read at start: looked at twice a second until it can be, then used as at start. RESTORED:
// the player is in the world and applyRestored() has run, so what the file changes is acted on here.
void lateSettings(bool restored) {
    if (g_firstRead.known || vl::ticks() < g_nextFirstRead) return;
    g_nextFirstRead = vl::ticks() + 500;
    std::string text, why;
    if (g_firstRead.look(besideMe("ViceMenu.ini"), &text, kMaxIni, &why)) {
        if (restored) actOnChanges([&] { applySettings(text); });
        else applySettings(text);
        g_rebuildAll = g_dirtyPages = true;
        if (!g_luaOff.empty()) g_luaReload = true;  // the mods it switches off were loaded without it
    }
    if (g_firstRead.known) logLine("ViceMenu: ViceMenu.ini can be read now: its settings are in use, and changes are saved again");
}

void watchSettings() {
    if (!g_firstRead.known) return;  // lateSettings() has it
    if (vl::ticks() < g_nextWatch) return;
    g_nextWatch = vl::ticks() + 500;
    uint64_t now = 0;
    if (!vm::modifiedAt(besideMe("ViceMenu.ini"), &now)) return;
    if (!g_watch.moved(now)) return;
    std::string text;
    if (!readSettingsFile(&text) || text.empty()) {
        g_watch.retry();  // in use, or caught as it was rewritten: look again next time
        return;
    }
    if (!vm::FileWatch::changed(text, g_lastSaved)) return;
    const int lang = g_langChoice;
    // shortcut: an outside write wins over a menu change made in the 2 s before it that isn't saved yet; a key-by-key
    // merge with g_lastSaved would keep both.
    actOnChanges([&] { applySettings(text); });
    if (g_langChoice != lang) g_rebuildAll = true;
    g_dirtyPages = true;
    logLine("ViceMenu: ViceMenu.ini changed on disk, read again");
}

// Restored toggles and choices that act when set (clock freeze, gravity, rain, wind, ...): once the player exists.
void applyRestored() {
    for (int pg : {PLAYER_P, WEAPONS_P, VEHICLE_P, TELEPORT_P, WEATHER_P, WORLD_P})  // the time mod restores its own
        for (auto& it : g_pages[pg].items) {
            if (it.flag && *it.flag && it.onToggle) it.onToggle(true);
            if (it.value && *it.value && it.onChoice) it.onChoice(*it.value);
        }
}

// ---------------------------------------------------------------------------
// Update check: off unless turned on; then one HTTPS request per launch to GitHub's latest-release API (no data
// sent but the request itself and the User-Agent "ViceHook"). shortcut: a hot reload while the request runs would
// unload this code under the thread; the 5 s timeouts keep that window short.
// ---------------------------------------------------------------------------
// B34: the update check is ViceHook's (updatesState and the rest, docs/PLUGINS.md "Update check"): the answer is in
// ViceHook.ini, ViceHook asks GitHub once per start when it is yes and shows the notices itself. ViceMenu asks the
// question, keeps a toggle in Misc and shows what was found on its Updates page. With a ViceHook older than that there
// is no check, so the question isn't asked.
void syncUpdateAnswer() {
    static auto state = menuProc<decltype(::updatesState)>("updatesState");
    g_updateAnswer = state ? state() : 0;
    g_checkUpdates = g_updateAnswer == 1;
}
void setUpdateAnswer(bool yes) {
    static auto answer = menuProc<decltype(::updatesAnswer)>("updatesAnswer");
    static auto check = menuProc<decltype(::updatesCheck)>("updatesCheck");
    if (answer) answer(yes ? TRUE : FALSE);
    g_updateAnswer = yes, g_checkUpdates = yes;
    if (yes && check) check();  // a yes later than the start's own pass: one now
}
// Updates: what ViceHook's last pass found, ViceHook first, then each plugin whose manifest names its releases; a newer
// one with its release file and that file's SHA-256 to check it by. Nothing is downloaded.
void buildUpdates() {
    static auto status = menuProc<decltype(::updatesStatus)>("updatesStatus");
    static auto list = menuProc<decltype(::updatesList)>("updatesList");
    Page& p = g_pages[UPDATES_P];
    p.title = tr("Updates");
    p.items.clear();
    if (!status || !list) return p.items.push_back(info("This ViceHook has no update check"));
    if (g_updateAnswer != 1) {
        p.items.push_back(info("The update check is off: nothing goes online"));
        p.items.push_back(info("Misc turns it on"));
        return;
    }
    int requests = 0;
    const int st = status(&requests);
    if (st != 2) return p.items.push_back(info("Asking GitHub..."));
    std::vector<VhUpdate> found(static_cast<size_t>(std::max(0, list(nullptr, 0))));
    found.resize(static_cast<size_t>(std::max(0, list(found.data(), static_cast<int>(found.size())))));
    for (const VhUpdate& u : found) {
        if (!u.answered) {
            p.items.push_back(info(trf("%s: no answer from GitHub", u.name)));
        } else if (!u.newer) {
            p.items.push_back(info(trf("%s %s is the latest", u.name, u.current)));
        } else {
            p.items.push_back(info(trf("%s %s is out (this is %s)", u.name, u.latest, u.current)));
            if (u.file[0]) p.items.push_back(info(std::string("  ") + u.file));
            if (strlen(u.sha256) == 64) {
                p.items.push_back(info(std::string("  sha256 ") + std::string(u.sha256, 32)));
                p.items.push_back(info(std::string("         ") + (u.sha256 + 32)));
            }
            if (u.url[0]) p.items.push_back(info(std::string("  ") + u.url));
        }
    }
    p.items.push_back(action("Check now", [] {
        static auto check = menuProc<decltype(::updatesCheck)>("updatesCheck");
        if (check && check()) notify("Asking GitHub for updates");
        else notify("Not now: a check ran under a minute ago");
    }));
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------
std::atomic<long> g_pressed[K_COUNT];  // presses seen by onKey (the input thread), taken by the script thread
void forgetPresses() {
    for (auto& p : g_pressed) p.exchange(0);
}

// What Enter does on a row: open its page, switch its toggle, run its action, or tell its choice again.
void useItem(Item& it) {
    if (it.page >= 0) g_stack.push_back(it.page);
    else if (it.flag) {
        *it.flag = !*it.flag;
        if (it.onToggle) it.onToggle(*it.flag);
    } else if (it.action) {
        it.action();
        // Presses made while it ran (a long one hides the menu and frees the pad) don't count: they re-ran it (#18).
        for (auto& p : g_pressed) p.exchange(0);
    } else if (it.value && it.onChoice) it.onChoice(*it.value);
}
std::atomic<long> g_held[K_COUNT];
std::vector<vm::Hotkey> g_hotPressed;  // keys pressed while the menu was closed (vk, mods, pad): run at the next input pass
int g_mods;     // Ctrl, Shift and Alt held (vm::CH_)
int g_padHeld;  // pad buttons held (vm::padBit)
std::set<int> g_menuDown;       // keys the menu kept from the game, still down: kept until let go, menu closed or not
bool g_numLock = true;          // read at start, then followed from the keys seen (Num 5 with NumLock off is VK_CLEAR)
bool g_asked;                   // the update question was put this run

Key padKey(DWORD vk) {
    switch (vk) {
        case VK_GAMEPAD_DPAD_UP: return K_UP;
        case VK_GAMEPAD_DPAD_DOWN: return K_DOWN;
        case VK_GAMEPAD_DPAD_LEFT: return K_LEFT;
        case VK_GAMEPAD_DPAD_RIGHT: return K_RIGHT;
        case VK_GAMEPAD_A: return K_SELECT;
        case VK_GAMEPAD_B: return K_BACK;
        case VK_GAMEPAD_Y: return K_FAV;
        default: return K_NONE;
    }
}

bool g_yFavourite;  // Y is down for Favourite, which it does when let go unless it opened or closed the menu with the d-pad

bool searching() { return g_open && g_stack.back() == SEARCH_P; }
bool naming() { return g_open && g_stack.back() == NAME_P; }
bool g_shift;

void noteNumLock(DWORD vk) {
    if (vk == VK_NUMLOCK) g_numLock = !g_numLock;
    else if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) g_numLock = true;
    else if (vk == VK_CLEAR) g_numLock = false;
}

// A key down while a menu key or hotkey is being set.
void captureKey(DWORD vk) {
    // A hotkey takes a pad combo: two or more buttons held (B alone cancels, as Esc).
    const bool combo = !g_capture.id.empty() && vm::bitCount(g_padHeld) >= 2 && vm::padBit(static_cast<int>(vk));
    if (vk == VK_ESCAPE || (vk == VK_GAMEPAD_B && g_padHeld == vm::padBit(VK_GAMEPAD_B))) {
        g_capture.active = false;
        return notify("Not changed");
    }
    if (g_capture.hook >= 0) return captureHookKey(vk);
    if (!combo && (vk <= VK_XBUTTON2 || (vk >= VK_GAMEPAD_A && vk <= VK_GAMEPAD_RIGHT_THUMBSTICK_LEFT))) return;  // mouse, pad
    switch (vk) {  // Ctrl, Shift and Alt: held for the key that comes next
        case VK_SHIFT: case VK_CONTROL: case VK_MENU: case VK_LSHIFT: case VK_RSHIFT: case VK_LCONTROL: case VK_RCONTROL:
        case VK_LMENU: case VK_RMENU:
            return;
    }
    int set = combo || vk == VK_DELETE ? 0 : static_cast<int>(vk);  // Delete clears a second key or removes a hotkey
    const int mods = g_capture.id.empty() || combo ? 0 : g_mods, pad = combo ? g_padHeld : 0;
    const vm::Hotkey keys{set, "", mods, pad};
    std::string why;
    bool ok = g_capture.id.empty() ? g_bind.setMenuKey(g_capture.k, g_capture.slot, set, &why)
                                   : g_bind.setHotkey(g_capture.id, set, &why, mods, pad);
    if (!ok) return notifyf("%s: %s; press another key (Esc cancels)", vm::chordName(keys, true).c_str(), why.c_str());
    g_capture.active = false;
    g_dirtyPages = true;
    if (g_capture.id.empty()) notifyf("%s: %s", g_capture.label.c_str(), keyName(set).c_str());
    else if (set || pad) notifyf("Hotkey %s: %s", vm::chordName(keys, true).c_str(), g_capture.label.c_str());
    else notifyf("%s: hotkey removed", g_capture.label.c_str());
}

// B30: while open the menu is an input owner, pushed when it opens and popped when it closes (ViceHook 0.20.0 and
// older have no stack: the menu always has input there). Under another owner (another menu or a Lua mod's window opened
// over it) it neither acts on keys nor keeps them from the game; it still draws.
// The name page a mod asked for (vh.ask_text) is an owner of its own, pushed over whoever asked: a mod's window that
// holds input itself would else keep the keys from the page.
int g_inputOwner = 0, g_nameOwner = 0;
bool askPage() { return naming() && g_nameFor == NAME_LUA; }
bool menuHasInput() {
    static auto isTop = menuProc<decltype(::inputOwnerIsTop)>("inputOwnerIsTop");
    return !g_inputOwner || !isTop || isTop(g_inputOwner) || (g_nameOwner && isTop(g_nameOwner));
}
void syncInputOwner() {
    static auto push = menuProc<decltype(::inputOwnerPush)>("inputOwnerPush");
    static auto pop = menuProc<decltype(::inputOwnerPop)>("inputOwnerPop");
    if (!push || !pop) return;
    if (g_open && !g_inputOwner) g_inputOwner = push(g_module, "ViceMenu", VH_BLOCK_PAD_NAV);
    else if (!g_open && g_inputOwner) pop(g_inputOwner), g_inputOwner = 0;
    if (askPage() && !g_nameOwner) g_nameOwner = push(g_module, "ViceMenu name page", VH_BLOCK_PAD_NAV);
    else if (!askPage() && g_nameOwner) pop(g_nameOwner), g_nameOwner = 0;
}

void onKey(DWORD vk, WORD, BYTE, BOOL, BOOL, BOOL, BOOL isUpNow) {
    const bool mine = menuHasInput();
    // Lua mods see every key (vh.key_down); vh.on_key only those the menu isn't using.
    g_lua.key(static_cast<int>(vk), !isUpNow, mine && (g_open || g_capture.active || searching() || naming()));
    if (!isUpNow && !mine) return;  // another owner is over the menu: its keys aren't the menu's
    if (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT) g_shift = !isUpNow;
    int v = static_cast<int>(vk);
    const int mod = vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ? vm::CH_CTRL
                    : vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT    ? vm::CH_SHIFT
                    : vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU       ? vm::CH_ALT
                                                                              : 0;
    g_mods = isUpNow ? g_mods & ~mod : g_mods | mod;
    g_padHeld = isUpNow ? g_padHeld & ~vm::padBit(v) : g_padHeld | vm::padBit(v);
    if (isUpNow) {
        g_menuDown.erase(v);
        if (Key k = g_bind.menuKey(v) ? g_bind.menuKey(v) : padKey(vk)) g_held[k] = 0;
        if (vk == VK_GAMEPAD_Y && g_yFavourite) g_yFavourite = false, g_pressed[K_FAV] += mine;
        return;
    }
    noteNumLock(vk);
    if (g_capture.active) return captureKey(vk);
    if (searching()) {  // typing into the search field
        if (vk == VK_BACK && !g_query.empty()) {
            g_query.pop_back();
            g_dirtyPages = g_queryChanged = true;
            return;
        }
        if (char c = vm::searchChar(static_cast<int>(vk))) {
            if (g_query.size() < 40) g_query += c;
            g_dirtyPages = g_queryChanged = true;
            return;
        }
    }
    if (naming()) {  // typing a name
        if (vk == VK_BACK && !g_name.empty()) {
            g_name.pop_back();
            g_dirtyPages = true;
            return;
        }
        if (char c = vm::nameChar(static_cast<int>(vk), g_shift)) {
            if (g_name.size() < vm::kMaxName) g_name += c;
            g_dirtyPages = true;
            return;
        }
    }
    if (!g_open && vm::padBit(v) && vm::bitCount(g_padHeld) >= 2 && g_bind.hotkey(0, 0, g_padHeld))  // a pad combo
        return g_hotPressed.push_back({0, "", 0, g_padHeld});
    Route r = route(g_bind, v, g_open, g_mods);
    if (r.keepFromGame) g_menuDown.insert(v);
    if (r.hot) return g_hotPressed.push_back({v, "", g_mods});
    if (!g_open && r.menuKey == K_NONE && g_lua.bound(v)) return g_hotPressed.push_back({v, ""});  // a Lua mod's key
    Key k = r.menuKey ? r.menuKey : padKey(vk);
    // d-pad down + Y, in either order: the second button opens or closes the menu. what the first did on its own stops
    // there, so a held d-pad doesn't go on stepping down
    if ((vk == VK_GAMEPAD_DPAD_DOWN || vk == VK_GAMEPAD_Y) && (g_padHeld & vm::padOpen()) == vm::padOpen()) {
        k = K_OPEN;
        g_held[K_DOWN] = 0, g_yFavourite = false;
    } else if (vk == VK_GAMEPAD_Y && k == K_FAV) {
        g_yFavourite = true;  // Favourite on the let-go: Y may be the start of d-pad down + Y
        return;
    }
    if (k == K_NONE) return;
    g_held[k] = 1;
    g_pressed[k]++;
}

void stepItem(Item& it, int dir);
// Keys pressed with the menu closed: the hotkey on them that works now (on foot or in a vehicle), else a Lua mod's.
void runHotkey(const vm::Hotkey& keys) {
    if (!g_bind.match(keys.vk, keys.mods, keys.pad, -1)) {
        if (!keys.pad) g_lua.hotkey(keys.vk);
        return;
    }
    const Ped me = PLAYER::PLAYER_PED_ID();
    const Hotkey* h = g_bind.match(keys.vk, keys.mods, keys.pad, PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE) ? 2 : 1);
    if (!h) return;  // it works only in a vehicle, or only on foot
    Item* it = findItem(h->id);
    if (!it) return notifyf("Hotkey %s: no menu item \"%s\"", vm::chordName(*h, true).c_str(), h->id.c_str());
    if (it->page >= 0) {  // a page: the menu opens on it
        g_open = true;
        g_stack = {0, it->page};
        return;
    }
    if (it->value || it->onStep) {  // a choice: its next option; a stepper: one step
        stepItem(*it, 1);
        if (it->value) notifyText(it->label + ": " + it->options[*it->value], h->id + ": " + std::to_string(*it->value));
        return;
    }
    if (!it->flag) return it->action();
    *it->flag = !*it->flag;
    if (it->onToggle) it->onToggle(*it->flag);
    notifyText(it->label + ": " + tr(*it->flag ? "ON" : "OFF"), h->id + (*it->flag ? ": ON" : ": OFF"));
}

uint64_t g_repeatAt[K_COUNT];
bool take(Key k) {
    if (g_pressed[k].exchange(0)) {
        g_repeatAt[k] = vl::ticks() + 350;
        return true;
    }
    // Auto-repeat for held navigation keys.
    if (g_held[k] && k >= K_UP && k <= K_RIGHT && vl::ticks() >= g_repeatAt[k]) {
        g_repeatAt[k] = vl::ticks() + 70;
        return true;
    }
    return false;
}

// Back out of the page on top. The name page of a mod's vh.ask_text closes with no answer: the host is told.
void popPage() {
    if (g_stack.back() == NAME_P && g_nameFor == NAME_LUA) g_lua.askClosed();
    g_stack.pop_back();
}

bool g_askOpened;  // the menu was closed when a mod's vh.ask_text opened it
// The menu closes again with the page it was opened for: the question before a model change, or the name page, where F4
// or a name asked for by the menu itself ends that.
void closeAfterAsk() {
    if (!g_open && !g_stack.empty() && g_stack.back() == MODEL_ASK_P) g_stack.pop_back();  // F4 is a No as well
    if (std::find(g_stack.begin(), g_stack.end(), MODEL_ASK_P) == g_stack.end()) {
        g_modelAskThen = nullptr;
        if (g_modelAskOpened && g_open) g_open = false, saveSettings(true);
        g_modelAskOpened = false;
    }
    if (!g_askOpened) return;
    const bool page = std::find(g_stack.begin(), g_stack.end(), NAME_P) != g_stack.end();
    if (!g_open || (page && g_nameFor != NAME_LUA)) g_askOpened = false;
    else if (!page && !g_lua.askWaiting()) g_askOpened = false, g_open = false, saveSettings(true);
}

// Pages are only built again here, before any item is used: never from inside an item's own callback.
void refreshPages() {
    if (g_rebuildAll) {
        g_rebuildAll = false;
        rebuildAll();
    }
    // Keys in use: plugins and Lua mods claim keys at any time, so the page is built again each second it's shown
    static uint64_t keysAt = 0;
    if (g_open && !g_stack.empty() && g_stack.back() == KEYSINUSE_P && vl::ticks() - keysAt > 1000) {
        keysAt = vl::ticks();
        buildKeysInUse();
        clampCursors();
    }
    // Updates: ViceHook's pass may finish while it's shown, so the page is built again each second, as Keys in use
    static uint64_t updatesAt = 0;
    if (g_open && !g_stack.empty() && g_stack.back() == UPDATES_P && vl::ticks() - updatesAt > 1000) {
        updatesAt = vl::ticks();
        buildUpdates();
        clampCursors();
    }
    // Add-on models: the game's list, looked at each second while the menu is open (B73)
    for (AddonPage& p : g_addonPages)
        if (g_open && addonModels(p.kind) != p.models) p.models = addonModels(p.kind), g_dirtyPages = true;
    refreshSaves();
    if (g_dirtyPages) {
        g_dirtyPages = false;
        buildDynamic();
        clampCursors();
        if (g_queryChanged) g_cursor[SEARCH_P] = g_pages[SEARCH_P].items.size() > 1 ? 1 : 0;
        g_queryChanged = false;
    }
    if (g_offersDirty) {
        g_offersDirty = false;
        buildOffers();
        clampCursors();
    }
    if (g_lua.takeDirty()) {
        buildMods();
        clampCursors();
    }
    {   // Mods and its pages: built again each second while one is shown (time per frame, new zips, plugins)
        static uint64_t next;
        const int top = g_stack.back();
        const bool here = g_open && (top == MODLIST_P || top == MODZIP_P ||
                                     std::find(g_modListSlots.begin(), g_modListSlots.end(), top) != g_modListSlots.end());
        if (here && vl::ticks() >= next) {
            next = vl::ticks() + 1000;
            buildModList();
            clampCursors();
        }
    }
    static auto registryVersion = menuProc<decltype(::menuRegistryVersion)>("menuRegistryVersion");
    static auto takeOpen = menuProc<decltype(::menuTakeOpen)>("menuTakeOpen");
    if (registryVersion && registryVersion() != g_pluginVersion) {
        g_pluginVersion = registryVersion();
        buildPlugins();
        g_cursor.resize(g_pages.size(), 0);
        clampCursors();
    }
    if (const int asked = takeOpen ? takeOpen() : 0; asked && g_pluginSlot.count(asked)) {
        if (g_stack.back() != g_pluginSlot[asked]) g_stack.push_back(g_pluginSlot[asked]);
        g_open = true;
    }
    size_t mi, pi;
    if (g_lua.takeOpen(&mi, &pi) && mi < g_lua.mods().size() && pi < g_lua.mods()[mi]->pages.size()) {
        int at = g_lua.mods()[mi]->pages[pi].menu;
        if (at >= 0 && g_stack.back() != at) g_stack.push_back(at);
        g_open = true;
    }
    if (g_lua.takeBack() && g_stack.size() > 1) popPage();
    // The mod that asked was reloaded or switched off: nobody is left to give the name to
    if (g_stack.back() == NAME_P && g_nameFor == NAME_LUA && !g_lua.askWaiting()) g_stack.pop_back();
    std::string title, start;
    if (g_lua.takeAsk(&title, &start)) {
        g_nameTitle = title;
        if (!g_open) g_askOpened = true;
        g_open = true;
        startNaming(NAME_LUA, start);
        for (auto& p : g_pressed) p.exchange(0);  // the press that opened it is not one on Save
    }
}

// Left and Right on a row: a stepper's step, a choice's next or last option
void stepItem(Item& it, int dir) {
    if (dir && it.onStep) it.onStep(dir);
    if (dir && it.value) {
        int m = static_cast<int>(it.options.size());
        *it.value = ((*it.value + dir) % m + m) % m;
        if (it.onChoice) it.onChoice(*it.value);
    }
}
void goBack() {
    if (g_stack.size() > 1) popPage();
    else g_open = false, saveSettings(true);
}
std::map<int, int> g_firstRow;  // page -> the row the mouse scrolled to show first (none: the cursor centred)
void mouseMenu();  // below, with the menu's layout

void handleInput() {
    refreshPages();
    std::vector<vm::Hotkey> hot;
    hot.swap(g_hotPressed);
    if (!g_open)
        for (const vm::Hotkey& keys : hot) runHotkey(keys);
    if (take(K_OPEN)) {
        g_open = !g_open;
        if (!g_open) saveSettings(true);
        else if (g_updateAnswer < 0 && !g_asked) {  // asked once a run, until answered (then it is in the ini)
            g_asked = true;
            g_stack.push_back(ASK_P);
            g_cursor[ASK_P] = 0;
        }
    }
    if (!g_open) {  // presses made while closed (the d-pad is in use by the game) don't count later
        for (auto& p : g_pressed) p.exchange(0);
        return;
    }
    mouseMenu();  // first: a click can add pages, and that moves them all
    Page& page = g_pages[g_stack.back()];
    int& cur = g_cursor[g_stack.back()];
    int n = static_cast<int>(page.items.size());
    if (take(K_UP)) cur = (cur + n - 1) % n, g_firstRow.erase(g_stack.back());
    if (take(K_DOWN)) cur = (cur + 1) % n, g_firstRow.erase(g_stack.back());
    Item& it = page.items[cur];
    stepItem(it, take(K_RIGHT) ? 1 : take(K_LEFT) ? -1 : 0);
    if (it.model && take(K_FAV)) {
        bool had = isFav(it.model);
        if (had) g_favs.erase(std::remove(g_favs.begin(), g_favs.end(), it.model), g_favs.end());
        else if (g_favs.size() < kMaxFavs) g_favs.push_back(it.model);
        notifyf(had ? "Removed %s from favourites" : "Added %s to favourites", it.label.c_str());
        g_dirtyPages = true;
    } else if (favouritable(it) && take(K_FAV)) {
        auto at = std::find(g_favItems.begin(), g_favItems.end(), it.id);
        const bool had = at != g_favItems.end();
        if (had) g_favItems.erase(at);
        else if (g_favItems.size() < kMaxFavItems) g_favItems.push_back(it.id);
        notifyf(had ? "Removed %s from favourites" : "Added %s to favourites", tr(it.id.c_str()));
        g_dirtyPages = true;
    }
    if (take(K_HOTKEY) && hotkeyable(it)) g_capture = {true, K_NONE, 0, it.id, it.label};
    if (take(K_SELECT)) useItem(it);
    if (take(K_BACK)) goBack();
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------
// The look (theme.h): Misc's accent and layout, unless ViceMenu.theme beside ViceMenu.so says otherwise. That file is
// read again when it changes, so a theme is tried without a restart. applyTheme sets these each frame.
vm::Theme g_theme;
uint32_t kSel, kText, kDim, kOn;     // the theme's accent, text, dim and ON colours, for the other drawing here
float X, Y, W, HEAD, ROW, TS;        // the layout: top left, width, header and row height, text size
int kRows;
vm::Layout g_layout = vm::kLayouts[0];  // all of it, fitted to the window's shape
float g_wide = 1;                    // what a width made for a 16:9 window is multiplied by in this one
int g_banner = -1;                   // the theme's banner picture, -1: none
struct ThemeFile {
    vm::FileWatch watch;
    bool have = false;
    vm::Theme theme;
    int layout = -1;
    std::string banner;
} g_themeFile;
uint64_t g_themeLook;
// The game window's width / its height, looked up twice a second; the last one while it is minimised, 0 before there is one.
float windowAspect() {
    static float aspect;
    static uint64_t next;
    if (vl::ticks() >= next) {
        next = vl::ticks() + 500;
        int w = 0, h = 0;
        if (gameWindowSize(&w, &h) && w > 0 && h > 0) aspect = static_cast<float>(w) / h;
    }
    return aspect;
}
void applyTheme() {
    if (vl::ticks() - g_themeLook >= 1000) {  // the file, once a second
        g_themeLook = vl::ticks();
        const std::string path = besideMe("ViceMenu.theme");
        uint64_t at = 0;
        if (!vm::modifiedAt(path, &at)) {
            g_themeFile.have = false, g_themeFile.watch = {};  // no file (any more): Misc's accent and layout
        } else if (g_themeFile.watch.moved(at)) {
            std::string text;
            if (FILE* f = fopen(path.c_str(), "rb")) {
                char b[4096];
                for (size_t got; (got = fread(b, 1, sizeof(b), f)) > 0;) text.append(b, got);
                fclose(f);
            }
            int bad = 0, layout = -1;
            g_themeFile.theme = vm::readTheme(text, &layout, &bad);
            g_themeFile.layout = layout, g_themeFile.have = true;
            char d[96];
            snprintf(d, sizeof(d), "ViceMenu: ViceMenu.theme read (%d lines skipped: not known or not valid)", bad);
            logLine(d);
        }
    }
    if (g_themeFile.have) {
        g_theme = g_themeFile.theme;
    } else {
        g_theme = vm::Theme{};
        const vm::Preset& p = vm::kPresets[std::clamp(S.accent, 0, vm::kPresetCount - 1)];
        g_theme.accent = p.accent, g_theme.header = p.header;
    }
    if (g_theme.banner != g_themeFile.banner) {
        g_themeFile.banner = g_theme.banner;
        g_banner = g_theme.banner.empty() ? -1 : createTexture(besideMe(std::string(g_theme.banner.begin(), g_theme.banner.end()).c_str()).c_str());
    }
    const vm::Layout& chosen = vm::kLayouts[std::clamp(g_themeFile.have && g_themeFile.layout >= 0 ? g_themeFile.layout : S.layout, 0, vm::kLayoutCount - 1)];
    const vm::Layout& l = g_layout = vm::fitLayout(chosen, windowAspect());
    g_wide = vm::widthScale(windowAspect());
    X = l.x, Y = l.y, W = l.w, HEAD = l.head, ROW = l.row, TS = l.ts, kRows = l.rows;
    kSel = g_theme.accent, kText = g_theme.text, kDim = g_theme.dim, kOn = g_theme.on;
}

// The mouse on the open menu: the row under it is highlighted, a click uses it (on a choice or stepper: the next option,
// or drag left and right through them), the wheel scrolls (on a page that fits, it moves the cursor), a right click goes back. Clicks and the wheel over the menu
// are kept from the game.
struct MouseMenu {
    uint32_t buttons = 0;
    int32_t wheel = 0;
    float x = -1, y = -1, dragX = 0;
    int dragRow = -1, dragPage = -1;
    bool dragged = false;
    bool pointer = false;  // a layer holds the cursor (larp's keyboard and mouse): the menu draws ViceHook's pointer
} g_mm;
void mouseMenu() {
    applyTheme();
    // Under a layer that pins the hidden cursor for its camera, the open menu takes the mouse on Windows: ViceHook keeps
    // its moves from the game and moves a pointer of the menu's own. Linux: PengVIn's pointer is the one the menu
    // follows, and ViceHook for Linux doesn't tell when its mouse look holds it, so the menu never draws its own
    const bool held = false;
    VhMouse m{};
    m.size = sizeof(m);
    const bool have = getMouseState(&m) != FALSE;
    g_mm.pointer = held && have;
    {   // the log: what the mouse looks like to the open menu, when that changes (M3 under larp, 2026-12-17)
        static int said = -1;
        const int now = held | have << 1 | (m.inside ? 4 : 0);
        if (now != said) {
            said = now;
            char l[160];
            snprintf(l, sizeof(l), "ViceMenu: mouse: state %d at %.3f %.3f, inside %d", have, m.x, m.y, m.inside);
            logLine(l);
        }
    }
    const uint32_t pressed = m.buttons & ~g_mm.buttons, released = g_mm.buttons & ~m.buttons;
    constexpr int kWheelDelta = 120;  // a notch, as Windows counts it (getMouseState's wheel)
    const int notches = (m.wheel - g_mm.wheel) / kWheelDelta;
    g_mm.wheel += notches * kWheelDelta;  // a part of a notch waits for the rest
    const bool moved = m.x != g_mm.x || m.y != g_mm.y;
    g_mm.buttons = m.buttons, g_mm.x = m.x, g_mm.y = m.y;
    if (!have || !m.inside) return void(g_mm.dragRow = -1);
    const int pg = g_stack.back();
    Page& page = g_pages[pg];
    const int n = static_cast<int>(page.items.size());
    int& cur = g_cursor[pg];
    auto wanted = g_firstRow.find(pg);
    const int first = vm::menuFirstRow(wanted == g_firstRow.end() ? -1 : wanted->second, cur, n, kRows);
    const int shown = std::min(n, kRows);
    const float top = Y + HEAD + ROW;
    const bool over = m.x >= X && m.x <= X + W && m.y >= Y && m.y < top + ROW * shown;
    if (over || g_mm.dragRow >= 0) blockGameInput(VH_BLOCK_MOUSE);
    if (over && notches) {
        int f = first;
        vm::menuWheel(notches, f, cur, n, kRows);
        g_firstRow[pg] = f;
        return;
    }
    const int row = over ? vm::menuRowAt(m.y, top, ROW, first, shown) : -1;
    if (row >= 0 && moved && g_mm.dragRow < 0) g_firstRow[pg] = first, cur = row;
    if ((pressed & 1) && row >= 0) {
        g_firstRow[pg] = first, cur = row;
        Item& it = page.items[row];
        if (it.value || it.onStep) g_mm = {g_mm.buttons, g_mm.wheel, g_mm.x, g_mm.y, m.x, row, pg, false, g_mm.pointer};
        else useItem(it);
        return;
    }
    if (g_mm.dragRow >= 0 && g_mm.dragPage == pg && g_mm.dragRow < n) {
        Item& it = page.items[g_mm.dragRow];
        const float step = 0.015f * g_wide;
        const int steps = static_cast<int>((m.x - g_mm.dragX) / step);
        for (int i = 0; i < std::abs(steps); i++) stepItem(it, steps > 0 ? 1 : -1);
        if (steps) g_mm.dragX += steps * step, g_mm.dragged = true;
        if (released & 1) {
            if (!g_mm.dragged) stepItem(it, 1);
            g_mm.dragRow = -1;
        }
    } else if (released & 1) {
        g_mm.dragRow = -1;
    }
    if ((pressed & 2) && over) goBack();
}

int previewTexture(const vm::Preview& preview) {
    static vm::native::Requests requests;
    const int native = requests.get(preview, [](const char* path) { return createTexture(path); });
    if (native != -1) return native;  // -2 while the overlay opens the store
    // Continue to support the existing optional files on unmapped rows,
    // a missing store, an unsupported codec or a previous ViceHook build.
    static const bool folder = vl::isDir(besideMe("VicePreviews"));
    if (!folder) return -1;

    static vm::PreviewCache cache;
    return cache.texture(preview, [](const std::string& path) {
        // beside ViceMenu.so: createTexture's relative paths start in ViceHook's folder, not plugins/
        const std::string file = besideMe(path.c_str());
        // A missing optional file is normal. Avoid createTexture's missing-file log.
        if (!vl::exists(file) || vl::isDir(file)) return -1;
        return createTexture(file.c_str());
    });
}

void drawPreview(const Item& row) {
    if (row.preview.kind == vm::Preview::None) return;
    const int id = previewTexture(row.preview);
    if (id < 0) return;

    const float pad = g_layout.pad;
    const float left = X + W * 2 + pad <= 1 ? X + W + pad : X - W - pad;  // beside the menu, on the side with room
    if (left < 0) return;  // a narrow window has room on neither
    const std::string label = row.preview.model ? row.preview.model : row.label;
    const float font = TS * (label.size() > 34 ? 0.65f : label.size() > 26 ? 0.80f : 1.f);
    drawRect(left, Y, W, ROW, g_theme.header);
    drawText(label.c_str(), left + pad, Y + 0.005f, font, kOn, 0);
    drawRect(left, Y + ROW, W, 0.003f, kSel);
    drawImage(id, left, Y + ROW + 0.003f, W, 0.f, 1.f);
}

// The pad's names for its buttons in the key hints: PlayStation's shapes while that pad is the one in use.
const char* padButton(char b) {
    const bool ps = getPadKind() == VH_PAD_PLAYSTATION;
    switch (b) {
        case 'A': return ps ? "\xE2\x9C\x95" : "A";       // a cross
        case 'B': return ps ? "\xE2\x97\x8B" : "B";       // a circle
        case 'Y': return ps ? "\xE2\x96\xB3" : "Y";       // a triangle
        default: return "d-pad";
    }
}

// The highlighted row's help (help.h, by its English name), else a line for its kind; null for a line to read.
// help.h names a row by its English label: a link's id without " (page)".
std::string helpKey(const Item& it) {
    if (!it.en.empty()) return it.en;  // a builder's row, its id kept or cleared
    const size_t n = it.id.size();
    return it.page >= 0 && n > 7 && it.id.compare(n - 7, 7, " (page)") == 0 ? it.id.substr(0, n - 7) : it.id;
}
std::string helpOf(const Item& it) {
    static const std::map<std::string, const char*> table(std::begin(kHelp), std::end(kHelp));
    auto f = table.find(helpKey(it));
    if (f != table.end() && *f->second) return tr(f->second);
    if (it.model) return trf("Enter spawns it. Num * or %s adds it to Favourites.", padButton('Y'));
    if (it.page >= 0) return tr("Enter opens this page.");
    if (it.flag) return tr("Enter turns it on or off.");
    if (it.value || it.onStep) return tr("Left and Right change it.");
    if (it.action) return tr("Enter runs it.");
    return "";
}
int markOf(const Item& it) {
    static const std::map<std::string, int> table(std::begin(kMarks), std::end(kMarks));
    auto f = table.find(helpKey(it));
    return f == table.end() ? 0 : f->second;
}
// TEXT in lines no wider than WIDTH (a fraction of the window) at SIZE, broken after a space, or between two
// characters for a language without spaces; at most MOST lines. Whole when the window's width isn't known yet.
std::vector<std::string> fitLines(const std::string& text, float width, float size, size_t most = 3) {
    std::vector<std::string> lines;
    std::string line;
    size_t space = std::string::npos;  // in LINE: where it can break
    for (size_t i = 0; i < text.size();) {
        size_t n = 1;
        while (i + n < text.size() && (static_cast<unsigned char>(text[i + n]) & 0xC0) == 0x80) n++;  // one character
        std::string next = line + text.substr(i, n);
        if (!line.empty() && getTextWidth(next.c_str(), size) > width && lines.size() + 1 < most) {
            if (space != std::string::npos && text[i] != ' ') {
                lines.push_back(line.substr(0, space));
                line = line.substr(space + 1) + text.substr(i, n);
            } else {
                lines.push_back(line);
                line = text[i] == ' ' ? "" : text.substr(i, n);
            }
            space = std::string::npos;
        } else {
            line = std::move(next);
        }
        if (text[i] == ' ') space = line.size() - 1;
        i += n;
    }
    if (!line.empty()) lines.push_back(line);
    return lines;
}
// TEXT in rows that fit the layout in use, at most eight.
std::vector<std::string> rowLines(const std::string& text) {
    if (W <= 0) applyTheme();  // a page made before the menu was first drawn
    return fitLines(text, W - 2 * g_layout.pad, TS, 8);
}

void draw() {
    applyTheme();
    static float laidOut;  // the width the pages' long lines were split for: another one, and they are split again
    if (W != laidOut) laidOut = W, g_dirtyPages = true;
    Page& page = g_pages[g_stack.back()];
    int cur = g_cursor[g_stack.back()];
    int n = static_cast<int>(page.items.size());
    auto wanted = g_firstRow.find(g_stack.back());
    int first = vm::menuFirstRow(wanted == g_firstRow.end() ? -1 : wanted->second, cur, n, kRows);
    int shown = std::min(n, kRows);
    if (cur >= 0 && cur < n) drawPreview(page.items[cur]);

    vm::MenuView view;
    view.title = page.title;
    view.count = std::to_string(cur + 1) + " / " + std::to_string(n);
    for (int i = first; i < first + shown; i++) {
        Item& it = page.items[i];
        vm::MenuRow r;
        r.label = it.label, r.selected = i == cur;
        if (it.page >= 0) r.right = ">";
        else if (it.flag) r.right = *it.flag ? tr("ON") : tr("OFF"), r.on = *it.flag;
        else if (it.value) r.right = "< " + it.options[*it.value] + " >";
        else if (it.onStep) r.right = "< >";
        else if (it.model && isFav(it.model)) r.right = "*", r.on = true;
        if (const Hotkey* hk = it.id.empty() ? nullptr : g_bind.hotkeyFor(it.id))
            r.right = "[" + vm::chordName(*hk, true) + "]" + (r.right.empty() ? "" : "  " + r.right);
        if (const int mark = markOf(it)) r.badge = mark == kMarkNew ? tr("NEW") : tr("EXPERIMENTAL");
        view.rows.push_back(std::move(r));
    }
    // Lines in kOn first (a key to press now, NumLock), then the keys.
    std::vector<std::string> note, foot;
    if (g_capture.active) {
        note.push_back(trf("Press a key for: %s", g_capture.label.c_str()));
        note.push_back(g_capture.hook >= 0                           ? tr("Delete turns it off, Esc cancels")
                       : g_capture.id.empty() && g_capture.slot == 0 ? tr("Esc cancels")
                                                                     : tr("Delete removes it, Esc cancels"));
    }
    if (numLockHint(g_bind, g_numLock)) {
        note.push_back(tr("NumLock is off: the Num keys act as arrows"));
        note.push_back(tr("Turn it on, or use arrows, Enter, Backspace"));
    }
    foot.push_back(trf("%s or %s: move", pairText(K_UP, K_DOWN).c_str(), padButton('D')));
    foot.push_back(trf("%s or %s: change", pairText(K_LEFT, K_RIGHT).c_str(), padButton('D')));
    foot.push_back(trf("%s or %s: select", keysText(K_SELECT).c_str(), padButton('A')));
    foot.push_back(trf("%s or %s: back", keysText(K_BACK).c_str(), padButton('B')));
    if (n && (page.items[cur].model || favouritable(page.items[cur])))
        foot.push_back(trf("%s or %s: favourite", keysText(K_FAV).c_str(), padButton('Y')));
    if (cur >= 0 && cur < n) view.help = fitLines(helpOf(page.items[cur]), W - 2 * g_layout.pad, TS * 0.74f);
    if (cur >= first && cur < first + shown) {  // a text cut to fit its row is whole under the page, before the row's help
        const vm::MenuRow& on = view.rows[cur - first];
        const vm::RowTexts fit = vm::rowTexts(on, g_layout);
        if (fit.label != on.label || fit.right != on.right) {
            const auto whole = fitLines(fit.right == on.right ? on.label : on.label + "  " + on.right, W - 2 * g_layout.pad, TS * 0.74f);
            view.help.insert(view.help.begin(), whole.begin(), whole.end());
        }
    }
    if (n && hotkeyable(page.items[cur])) foot.push_back(trf("%s: set a hotkey", keysText(K_HOTKEY).c_str()));
    view.notes = std::move(note), view.hints = std::move(foot);
    vm::drawMenu(g_theme, g_layout, g_banner, view);
    // The menu's own pointer while a layer holds the cursor (mouseMenu): an arrow, white on a dark edge
    static auto poly = menuProc<decltype(::drawPoly)>("drawPoly");
    if (g_mm.pointer && poly) {
        const float x = g_mm.x, y = g_mm.y;
        const float k = g_wide;
        const float edge[] = {x - 0.002f * k, y - 0.004f, x - 0.002f * k, y + 0.034f, x + 0.019f * k, y + 0.024f};
        const float fill[] = {x, y, x, y + 0.028f, x + 0.015f * k, y + 0.021f};
        poly(edge, 3, 0x000000E0), poly(fill, 3, 0xFFFFFFFF);
    }
}

void drawHud() {
    const float k = S.showCoords || S.showSpeed ? vm::widthScale(windowAspect()) : 1;  // the menu may be closed
    if (S.showCoords) {
        Entity e = mover();
        Vector3 p = ENTITY::GET_ENTITY_COORDS(e, FALSE);
        char b[96];
        snprintf(b, sizeof(b), "X %.1f  Y %.1f  Z %.1f", p.x, p.y, p.z);
        float x = 0.40f, w = 0.20f;
        vm::scaleBox(x, w, k);
        drawRect(x, 0.005f, w, 0.03f, 0x0E1118D0);
        drawText(b, x + w / 2, 0.009f, 0.018f, kText, 1);
    }
    if (S.showSpeed) {
        char b[48];
        snprintf(b, sizeof(b), "%.0f km/h", ENTITY::GET_ENTITY_SPEED(mover()) * 3.6f);
        float x = 0.86f, w = 0.12f;
        vm::scaleBox(x, w, k);
        drawRect(x, 0.86f, w, 0.05f, 0x0E1118D0);
        drawText(b, x + w / 2, 0.866f, 0.030f, kOn, 1);
    }
}

// menu_opened and menu_closed, when the menu opened or closed since the last call
// M30, the warning on a save: when the game's autosave starts (ViceHook's save_started event) and a mod is on, a short notice
// names the mods a save made now may not load without. Misc's toggle turns it off (ViceMenu.ini saveWarning=0). At most one
// in two minutes (the autosave retries). The pause-menu save is not seen: ViceHook has no event for it.
std::string g_saveWarningText;  // the last notice made
std::vector<std::string> activeModNames() {
    std::vector<std::string> names;
    for (int i = 0, n = getPluginCount(); i < n; i++) {
        char name[1024] = {};
        uint32_t err = 0;
        if (getPluginInfo(i, name, sizeof name, &err) < 0 || err || !name[0]) continue;
        std::string base = name;
        if (const size_t dot = base.rfind('.'); dot != std::string::npos) base.resize(dot);
        // ours: no save depends on them (ViceLua stands aside while ViceMenu runs its mods, listed below)
        if (!strcasecmp(base.c_str(), "ViceMenu") || !strcasecmp(base.c_str(), "ViceLua") || !strncasecmp(base.c_str(), "ViceHook", 8))
            continue;
        names.push_back(base);
    }
    for (auto& m : g_lua.mods())
        if (m->on && !m->builtin()) names.push_back(m->name.empty() ? m->folder : m->name);
    return names;
}
uint64_t g_saveWarningLast;  // when the last notice was made
void saveWarning(bool force = false) {
    if (!S.saveWarning || (!force && g_saveWarningLast && vl::ticks() - g_saveWarningLast < 120000)) return;
    const std::vector<std::string> names = activeModNames();
    if (names.empty()) return;
    g_saveWarningLast = vl::ticks();
    std::string list;
    for (size_t i = 0; i < names.size() && i < 3; i++) list += (i ? ", " : "") + names[i];
    if (names.size() > 3) list += ", " + trf("and %d more", static_cast<int>(names.size()) - 3);
    g_saveWarningText = trf("Saving with mods on: %s. The save may not load without them.", list.c_str());
    notifyText(g_saveWarningText, g_saveWarningText);
}

void tickMenuEvents() {
    if (static bool wasOpen; g_open != wasOpen) {
        wasOpen = g_open;
        g_luaGame.emit(g_open ? "menu_opened" : "menu_closed", "{}");
    }
}

// a number or a true or false in a flat JSON object, NaN when it isn't there
double jsonNumber(const std::string& json, const std::string& key) {
    size_t at = json.find("\"" + key + "\"");
    if (at == std::string::npos || (at = json.find(':', at)) == std::string::npos) return NAN;
    while (++at < json.size() && json[at] == ' ') {}
    if (json.compare(at, 4, "true") == 0) return 1;
    if (json.compare(at, 5, "false") == 0) return 0;
    return atof(json.c_str() + at);
}

void tickMissionEvents() {
    static int subs[2];
    static auto sub = menuProc<decltype(::eventSubscribe)>("eventSubscribe");
    static auto unsub = menuProc<decltype(::eventUnsubscribe)>("eventUnsubscribe");
    if (!sub || !unsub) return;
    const bool want = g_lua.wantsEvent("mission_started") || g_lua.wantsEvent("mission_ended");
    if (want == (subs[0] != 0)) return;
    static const char* const names[] = {"mission_started", "mission_ended"};
    for (int i = 0; i < 2; i++) {
        if (want) subs[i] = sub(g_module, names[i], [](const char*, const char*, void*) {}, nullptr);
        else unsub(subs[i]), subs[i] = 0;
    }
}

// One frame of the menu: keys, the page, drawing.
void menuFrame(bool restored) {
    syncInputOwner();
    readHookKeys();
    handleInput();
    passHookKeysWhileWaiting(g_open && g_capture.active && menuHasInput());
    closeAfterAsk();
    syncInputOwner();  // a name page that opened or closed just now
    g_lua.askShown(askPage() && menuHasInput(), askPage());
    g_lua.frame();
    tickMissionEvents();
    tickHeld();
    tickModJobs();
    tickSaves();
    if (g_open) {
        draw();
    }
    if (g_open && menuHasInput()) {
        blockGameInput(VH_BLOCK_PAD_NAV | (searching() || naming() || g_capture.active ? VH_BLOCK_KEYBOARD : 0));
        for (int vk = 1; vk < 256; vk++)  // the menu's own keys (numpad, arrows, Enter, Backspace ...); not the rest
            if (route(g_bind, vk, true).keepFromGame) blockGameKey(vk);
    }
    for (int vk : g_menuDown) blockGameKey(vk);  // until let go, also after the menu closed
    drawHud();
    lateSettings(restored);
    saveSettings(false);
    if (restored) watchSettings();
    guardSaves();
    modelAfterSave();
    tickMenuEvents();
    WAIT(0);
}

// The menu tree for ViceHook's console line "menu" and its MCP tool (W11): "vicehook.menu.tree" {"id":N} is answered
// with "vicehook.menu.tree.result" {"id","pages":[{"title","items":[{"label","kind","value"}]}],"open","row","input"}:
// "row" is the highlighted row of the open page (from 0), "input" whether the menu has input (B30). kind is
// action, toggle, choice, step, page or info; value is what the menu shows beside it, else "". An event holds up to
// 32 KiB, so pages are listed in order until about 30,000 bytes, and "more" says how many pages were left out.
void jsonText(std::string& out, const std::string& s) {
    out += '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') out += '\\', out += static_cast<char>(c);
        else if (c < 0x20) {
            char b[8];
            snprintf(b, sizeof(b), "\\u%04x", c);
            out += b;
        } else out += static_cast<char>(c);
    }
    out += '"';
}
std::string menuTreeJson(double id) {
    char head[48];
    snprintf(head, sizeof(head), "{\"id\":%.0f,\"pages\":[", id);
    std::string out = head;
    size_t listed = 0;
    for (; listed < g_pages.size(); listed++) {
        const Page& pg = g_pages[listed];
        std::string one = listed ? ",{\"title\":" : "{\"title\":";
        jsonText(one, pg.title);
        one += ",\"items\":[";
        for (size_t i = 0; i < pg.items.size(); i++) {
            const Item& it = pg.items[i];
            const char* kind = it.page >= 0 ? "page" : it.flag ? "toggle" : it.value && !it.options.empty() ? "choice"
                             : it.onStep ? "step" : it.action ? "action" : "info";
            std::string value = it.flag ? (*it.flag ? "on" : "off")
                              : it.value && *it.value >= 0 && *it.value < static_cast<int>(it.options.size()) ? it.options[*it.value] : "";
            one += i ? ",{\"label\":" : "{\"label\":";
            jsonText(one, it.label);
            one += std::string(",\"kind\":\"") + kind + "\",\"value\":";
            jsonText(one, value);
            one += "}";
        }
        one += "]}";
        if (out.size() + one.size() > 30000) break;
        out += one;
    }
    out += "],\"open\":";
    jsonText(out, g_open && !g_stack.empty() && g_stack.back() < static_cast<int>(g_pages.size()) ? g_pages[g_stack.back()].title : "");
    const int page = g_stack.empty() ? 0 : g_stack.back();
    out += ",\"row\":" + std::to_string(page < static_cast<int>(g_cursor.size()) ? g_cursor[page] : 0);
    out += std::string(",\"input\":") + (menuHasInput() ? "true" : "false");
    out += ",\"more\":" + std::to_string(g_pages.size() - listed) + "}";
    return out;
}

void scriptMain() {
    startSaves();
    g_numLock = vm::numLockOn();
    recallPeds();
    recallRiskYes();
    loadSettings();
    syncUpdateAnswer();  // with no ViceMenu.ini yet, nothing above asked ViceHook
    pickLanguage();
    build();
    char hello[160];
    snprintf(hello, sizeof(hello), "ViceMenu ready on game build %u, %s; ViceMenu.ini: %d values not read", getGameVersion(),
             g_lang ? g_lang->code.c_str() : "English", g_iniBad);
    logLine(hello);
    // Every event on ViceHook's bus goes to the Lua mods (queued: handed to them in their next frame).
    if (auto sub = menuProc<decltype(::eventSubscribe)>("eventSubscribe"))
        sub(g_module, "*", [](const char* name, const char* json, void*) {
            if (!strcmp(name, "save_started")) saveWarning();
            g_lua.event(name, json);
        }, nullptr);
    if (auto sub = menuProc<decltype(::eventSubscribe)>("eventSubscribe")) {
        sub(g_module, "vicehook.menu.tree", [](const char*, const char* json, void*) {
            static auto emit = menuProc<decltype(::eventEmit)>("eventEmit");
            const double id = json ? jsonNumber(json, "id") : NAN;
            if (emit) emit("vicehook.menu.tree.result", menuTreeJson(std::isnan(id) ? 0 : id).c_str());
        }, nullptr);
    }
    uint32_t v = getHookVersion();
    notifyf("ViceHook %d.%d.%d loaded: %s (or d-pad down + Y/Triangle) opens ViceMenu", v >> 16, (v >> 8) & 0xFF, v & 0xFF,
            keyLabel(K_OPEN).c_str());
    if (g_iniBad) notifyf("ViceMenu.ini: %d values not understood, left at their defaults", g_iniBad);
    // Insert unloads the plugins: the Lua mods put the game back first (vh.on_unload), as on Reload Lua mods. The menu's
    // threads end and are joined before ViceHook unloads ViceMenu.so, which would take their code away
    if (auto atUnload = menuProc<decltype(::unloadHandlerRegister)>("unloadHandlerRegister"))
        atUnload(g_module, [] {
            if (upInAir()) teleport(mover(), g_tp.from);
            letGo(), g_lua.close("reload");  // a held teleport ends here, or the player stays frozen
            g_workers.stopAll();
        });
    g_lua.loadAll(besideMe("scripts"));
    bool restored = false;
    for (;;) {
        if (!restored && me().valid()) {
            applyRestored();
            restored = true;
        }
        if (g_luaReload) {
            g_luaReload = false;
            reloadLua();
        }
        menuFrame(restored);
    }
}

}  // namespace

// ViceHook calls this once it has loaded ViceMenu.so. A reload or the game's end unregisters the script and the keyboard
// handler with the plugin (on Windows DllMain's detach did).
extern "C" __attribute__((visibility("default"))) void ViceHookOnLoad() {
    g_module = vhThisModule();
    scriptRegister(g_module, scriptMain);
    keyboardHandlerRegister(onKey);
}
