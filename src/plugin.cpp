// Better quests: random quests get targets that suit the quest giver and titles that suit the target.
#include "mt2fw/plugin.h"
#include "native_routes.h"
#include "rules.h"
#include <windows.h>
#include <bcrypt.h>
#include <intrin.h>
#include <cmath>
#include <deque>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <nlohmann/json.hpp>

namespace better {
namespace {
using Json = nlohmann::json;
constexpr const char* mod_id = "doodesch.better-quests";
constexpr const char* tab = "npc.quests";

// Layout of MT2.exe, Steam build 26719430.
namespace game {
constexpr uintptr_t npc_vtable = 0x1748d20, quest_vtable = 0x1750fb0, zone_vtable = 0x174c080, monster_vtable = 0x16c6b10, building_vtable = 0x16df760;
constexpr uintptr_t quest_manager = 0x13eb410;
constexpr uintptr_t generator = 0x3cb5d0, generator_return = 0x3cb6d7;  // the generator calls the quest setup only here
constexpr uintptr_t default_action = 0x4dbd60, assign_text = 0x11cb680, refresh_window = 0x7611b0;
constexpr size_t name_function = 0xa8, min_level_function = 0x2c0;  // virtual functions of every target
struct Pin {
    uintptr_t rva;
    size_t length;
    const char* sha256;
};
// The code that this mod calls or depends on, besides the hook targets that the framework checks.
constexpr Pin pins[] = {
    {generator, 1545, "6e86356729d4a9e262b6c5d409402bfca0ee3331e9512e455d40ad6b75d75cb1"},
    {default_action, 306, "6a431dc65d57f51760fb165df7781e0c0b00a3d8f6f0f32aefe53d16fa94497a"},
    {assign_text, 190, "33731b7d3d17dcd2f9b29aa5ce472d51b3b350c58ac499eda14cbd3566d29ce8"},
    {refresh_window, 403, "cb620287478441ddf20278153be34d67f581338af8b6903f02e61c6313ab8d17"},
};
// Actor
constexpr size_t uid = 0x18, name = 0x38, position = 0x110, region = 0x178;
// Region: its managers, and the arrays in them
constexpr size_t region_name = 0x810, buildings = 0x950, zones = 0x968, monsters = 0x988, npcs = 0x998;
constexpr size_t building_list = 0x410, monster_zone_list = 0x50, monster_list = 0x40, npc_list = 0x40, npc_list_step = 0x30;
constexpr size_t building_definition = 0x390, definition_features = 0x16c;
constexpr size_t monster_rank = 0x838, npc_kind = 0x80c, npc_quests = 0x868, npc_window = 0x978;
constexpr size_t zone_type = 0x24c;
constexpr int elite_rank = 1, monster_zone = 1;
constexpr size_t npc_kinds = 3;
// Quest
constexpr size_t quest_action = 0x78, quest_kills = 0x7c, quest_xp = 0x88, quest_gold = 0x8c;
constexpr size_t quest_owner = 0xb8, quest_owner_proxy = 0xc0, quest_goal = 0xf0, quest_goal_proxy = 0xf8;
constexpr int action_hunt = 1, action_elite = 6, action_none = 8, default_kills = 5, default_reward = -1;
}
template <class T> T& at(const void* object, size_t offset) {
    return *reinterpret_cast<T*>(reinterpret_cast<uintptr_t>(object) + offset);
}
// A native array: data, count and capacity.
struct Array {
    void** data;
    int32_t count;
    int32_t capacity;
};
// A weak pointer of the game is dead when its proxy holds null.
void* weak(const void* object, size_t target, size_t proxy) {
    void** const link = at<void**>(object, proxy);
    return link && *link ? at<void*>(object, target) : nullptr;
}
std::string text(const void* object, size_t offset) {
    const auto* const data = at<const char*>(object, offset);
    const auto size = at<size_t>(object, offset + 8);
    return data && size <= 4096 ? std::string(data, size) : std::string();
}

using Setup = void (*)(void* quest, int32_t type, void* goal, int32_t action, int32_t kills, void* giver);
using Title = void (*)(void* quest);

const MT2FW_Host* host = nullptr;
MT2FW_MT2_RoutesV1 routes{};
uintptr_t image = 0;
Setup original_setup = nullptr;
Title original_elite = nullptr, original_hunt = nullptr, original_visit = nullptr;
uint64_t subscriptions[4]{};
Random random;
double hunts = 0.5;
// The hooks run inside calls of the game, so their reports wait for the next update.
std::vector<std::pair<const char*, std::string>> reports;
void report(const char* level, std::string message) {
    if (reports.size() < 100) reports.emplace_back(level, std::move(message));
}

bool is_a(const void* object, uintptr_t vtable) { return object && at<uintptr_t>(object, 0) == image + vtable; }
void* region_of(const void* object) { return at<void*>(object, game::region); }
Kind building_kind(const void* building) {
    const void* const definition = at<void*>(building, game::building_definition);
    if (!definition) return Kind::scenery;
    const auto features = at<uint32_t>(definition, game::definition_features);
    static constexpr std::pair<int, Kind> known[]{
        {3, Kind::graveyard}, {2, Kind::start}, {11, Kind::travel}, {12, Kind::travel}, {14, Kind::travel}, {15, Kind::travel},
        {8, Kind::scenery}, {17, Kind::scenery}, {0, Kind::inn}, {6, Kind::blacksmith}, {1, Kind::shop}, {9, Kind::potions},
        {10, Kind::trinkets}, {4, Kind::tavern}, {5, Kind::dungeon}, {16, Kind::dungeon}, {7, Kind::landmark}, {13, Kind::scenery}};
    for (const auto& [feature, kind] : known)
        if ((features >> feature) & 1) return kind;
    return Kind::scenery;
}
Kind kind_of(const void* object) {
    if (is_a(object, game::zone_vtable)) return Kind::hunt;
    if (is_a(object, game::monster_vtable)) return Kind::elite;
    if (is_a(object, game::building_vtable)) return building_kind(object);
    if (is_a(object, game::npc_vtable)) {
        const auto kind = at<int32_t>(object, game::npc_kind);
        return kind == 0 ? Kind::giver : kind == 2 ? Kind::trainer : Kind::guard;
    }
    return Kind::other;
}
// The name that a title can hold. The game numbers unnamed buildings, for example "{building_...} #3".
std::string name_of(void* object, Kind kind) {
    if (kind == Kind::hunt || kind == Kind::other) return {};
    const auto name = text(reinterpret_cast<const void* (*)(void*)>(at<uintptr_t>(at<void*>(object, 0), game::name_function))(object), 0);
    return usable(name) ? name : std::string();
}

struct Goal {
    void* object = nullptr;
    Kind kind = Kind::other;
    std::string name;
};
// Everything in a region that a quest can lead to.
std::vector<Goal> goals_of(const void* region) {
    std::vector<Goal> goals;
    const auto each = [&](size_t manager, size_t list, uintptr_t vtable, const auto& wanted) {
        const void* const owner = at<void*>(region, manager);
        if (!owner) return;
        const auto& all = at<Array>(owner, list);
        for (int32_t i = 0; i < all.count; ++i) {
            void* const object = all.data[i];
            if (!is_a(object, vtable) || !wanted(object)) continue;
            const auto kind = kind_of(object);
            goals.push_back({object, kind, name_of(object, kind)});
        }
    };
    const auto any = [](const void*) { return true; };
    each(game::zones, game::monster_zone_list, game::zone_vtable, [](const void* zone) { return at<int32_t>(zone, game::zone_type) == game::monster_zone; });
    each(game::monsters, game::monster_list, game::monster_vtable, [](const void* monster) { return at<int32_t>(monster, game::monster_rank) == game::elite_rank; });
    each(game::buildings, game::building_list, game::building_vtable, any);
    for (size_t kind = 0; kind < game::npc_kinds; ++kind) each(game::npcs, game::npc_list + kind * game::npc_list_step, game::npc_vtable, any);
    return goals;
}
int level_of(void* goal) { return reinterpret_cast<int32_t (*)(void*)>(at<uintptr_t>(at<void*>(goal, 0), game::min_level_function))(goal); }
float distance(const void* first, const void* second) {
    return std::hypot(at<float>(first, game::position) - at<float>(second, game::position), at<float>(first, game::position + 8) - at<float>(second, game::position + 8));
}
void* goal_of(const void* quest) { return weak(quest, game::quest_goal, game::quest_goal_proxy); }
void* giver_of(const void* quest) {
    void* const giver = weak(quest, game::quest_owner, game::quest_owner_proxy);
    return is_a(giver, game::npc_vtable) && at<int32_t>(giver, game::npc_kind) == 0 ? giver : nullptr;
}
std::vector<void*> all_quests() {
    std::vector<void*> result;
    const void* const manager = *reinterpret_cast<void**>(image + game::quest_manager);
    if (!manager) return result;
    const auto& all = at<Array>(manager, 0x30);
    for (int32_t i = 0; i < all.count; ++i)
        if (is_a(all.data[i], game::quest_vtable) && giver_of(all.data[i])) result.push_back(all.data[i]);
    return result;
}

// What a new quest or a new title in one region depends on.
struct Scene {
    std::vector<Goal> goals;
    Names names;
    std::map<std::string, int> titles;            // how often the region uses a title
    std::unordered_map<const void*, int> visits;  // how many quests lead to a target
};
Scene scene_of(const void* region, const void* without) {
    Scene scene;
    scene.goals = goals_of(region);
    scene.names.region = text(region, game::region_name);
    for (const auto& goal : scene.goals)
        if (!goal.name.empty()) scene.names.targets.push_back(goal.name);
    for (const void* const quest : all_quests()) {
        if (quest == without || region_of(giver_of(quest)) != region) continue;
        ++scene.titles[text(quest, game::name)];
        if (const void* const goal = goal_of(quest)) ++scene.visits[goal];
    }
    return scene;
}
bool is_random_title(const std::string& title, const Names& names, void* goal, bool with_own) {
    const auto matches = [&](const Names& known) { return from_game(title, known) || (with_own && from_mod(title, known)); };
    if (title.empty() || matches(names)) return true;
    // The target can be in another region, which has other names.
    if (!goal || !region_of(goal) || contains(names.targets, name_of(goal, kind_of(goal)))) return false;
    return matches({{name_of(goal, kind_of(goal))}, text(region_of(goal), game::region_name)});
}
void set_title(void* quest, const std::string& title) {
    // The assignment of the game reads only the data and the size of the source.
    const std::pair<const char*, size_t> source{title.data(), title.size()};
    reinterpret_cast<void (*)(void*, const void*)>(image + game::assign_text)(&at<char>(quest, game::name), &source);
}
bool write_title(void* quest, const Scene& scene) {
    void* const goal = goal_of(quest);
    if (!goal) return false;
    const auto kind = kind_of(goal);
    const void* const region = region_of(goal);
    const auto title = pick_title(titles(kind, name_of(goal, kind), region ? text(region, game::region_name) : std::string()), scene.titles, random);
    if (title.empty()) return false;
    set_title(quest, title);
    return true;
}

struct Order {
    void* goal = nullptr;
    int32_t action = game::action_none, kills = 0;
};
Order order_for(void* goal) {
    const auto action = reinterpret_cast<int32_t (*)(void*)>(image + game::default_action)(goal);
    return {goal, action, action == game::action_hunt ? game::default_kills : action == game::action_elite ? 1 : 0};
}
// A better target for this quest of this giver. An empty order means that the region offers nothing new.
Order choose_goal(const Scene& scene, void* giver, const void* quest) {
    Giver state;
    std::vector<const void*> taken{giver, goal_of(quest)};
    const auto& own = at<Array>(giver, game::npc_quests);
    for (int32_t i = 0; i < own.count; ++i) {
        void* const goal = own.data[i] && own.data[i] != quest ? goal_of(own.data[i]) : nullptr;
        if (!goal) continue;
        taken.push_back(goal);
        state.quests.push_back(kind_of(goal));
        if (is_fight(state.quests.back())) state.level = std::max(state.level, level_of(goal));
    }
    std::vector<Candidate> candidates;
    for (const auto& goal : scene.goals) {
        const auto uses = scene.visits.find(goal.object);
        candidates.push_back({goal.kind, distance(giver, goal.object), is_fight(goal.kind) ? level_of(goal.object) : 0,
                              uses == scene.visits.end() ? 0 : uses->second, std::find(taken.begin(), taken.end(), goal.object) != taken.end()});
    }
    const int chosen = choose(candidates, state, hunts, random);
    return chosen < 0 ? Order{} : order_for(scene.goals[size_t(chosen)].object);
}

// The generator of the game and the Undo command both create quests here. Undo restores an old quest, so it passes unchanged.
void setup(void* quest, int32_t type, void* goal, int32_t action, int32_t kills, void* giver) {
    const bool generated = reinterpret_cast<uintptr_t>(_ReturnAddress()) == image + game::generator_return;
    if (!generated || !is_a(giver, game::npc_vtable) || !region_of(giver)) return original_setup(quest, type, goal, action, kills, giver);
    Scene scene;
    bool ready = false;
    try {
        scene = scene_of(region_of(giver), quest);
        if (const auto better = choose_goal(scene, giver, quest); better.goal) {
            goal = better.goal;
            action = better.action;
            kills = better.kills;
        }
        ready = true;
    } catch (const std::exception& error) {
        report("error", std::string("The game chose the target of a new quest: ") + error.what());
    }
    original_setup(quest, type, goal, action, kills, giver);
    if (!ready) return;
    try {
        if (write_title(quest, scene)) report("info", "New quest: " + text(quest, game::name));
        else report("warn", "No title fits the target of a new quest. It keeps the title of the game: " + text(quest, game::name));
    } catch (const std::exception& error) {
        report("error", std::string("A new quest keeps the title of the game: ") + error.what());
    }
}
// The game replaces the title when a quest gets another target, even a title that the player wrote.
void retitle(void* quest, Title original) {
    try {
        const void* const giver = giver_of(quest);
        const void* const region = giver ? region_of(giver) : nullptr;
        if (region) {
            const auto scene = scene_of(region, quest);
            const auto title = text(quest, game::name);
            if (!is_random_title(title, scene.names, goal_of(quest), true)) return report("info", "New target, the title stays: " + title);
            if (write_title(quest, scene)) return report("info", "New target: " + text(quest, game::name));
        }
        report("warn", "The game writes the title of a quest with a new target");
    } catch (const std::exception& error) {
        report("error", std::string("The game writes the title of a quest with a new target: ") + error.what());
    }
    original(quest);
}
void elite_title(void* quest) { retitle(quest, original_elite); }
void hunt_title(void* quest) { retitle(quest, original_hunt); }
void visit_title(void* quest) { retitle(quest, original_visit); }

struct Hook {
    const char* target;
    void* detour;
    void** original;
    bool prepared = false, enabled = false;
};
Hook hooks[] = {
    {"quest.setup.4dead0", reinterpret_cast<void*>(&setup), reinterpret_cast<void**>(&original_setup)},
    {"quest.title.elite.4de470", reinterpret_cast<void*>(&elite_title), reinterpret_cast<void**>(&original_elite)},
    {"quest.title.hunt.4de530", reinterpret_cast<void*>(&hunt_title), reinterpret_cast<void**>(&original_hunt)},
    {"quest.title.visit.4de590", reinterpret_cast<void*>(&visit_title), reinterpret_cast<void**>(&original_visit)},
};

// Everything below runs in framework callbacks on the game thread.
enum class Change { titles, quests, restore };
struct Job {
    void* quest;
    uint64_t giver_uid;
    Change change;
};
// A quest as it was before this mod changed it, for as long as the world is open.
struct Old {
    void* quest;
    uint64_t giver_uid;
    std::string title, now;
    void* goal = nullptr;  // null when the target stayed
    uint64_t goal_uid = 0;
    int32_t action = 0, kills = 0;
};
struct Counts {
    size_t all = 0, titles = 0, quests = 0;
    std::unordered_map<uint64_t, std::vector<void*>> givers;  // random quests by the UID of their giver
};
std::deque<Job> jobs;
std::vector<Old> olds;
Counts counts;
size_t finished = 0, skipped = 0;
bool world_open = false, blocked = false, window_open = false, tab_added = false, tab_rows = false;
bool tab_visible = false;
uint64_t next_check = 0, next_count = 0;
std::string last_failure;
Json tab_state;

Json request(const char* operation, const Json& arguments) {
    static std::vector<char> output(4 * 1024 * 1024);  // the smallest buffer the framework accepts
    const auto encoded = arguments.dump(-1, ' ', false, Json::error_handler_t::replace);
    const auto length = host->request(host->context, operation, encoded.c_str(), output.data(), output.size());
    if (!length || length > output.size()) throw std::runtime_error(std::string("No framework response for ") + operation);
    const auto response = Json::parse(output.data(), output.data() + length - 1);
    if (!response.value("ok", false)) throw std::runtime_error(std::string(operation) + ": " + response.value("error", std::string("failed")));
    return response.at("result");
}
void log(const char* level, const std::string& message) {
    try {
        request("log", {{"level", level}, {"message", message}});
    } catch (const std::exception& error) {
        OutputDebugStringA(("error: Better Quests: " + message + "; log failed: " + error.what() + "\n").c_str());
    }
}
// A cause that repeats every update is written once.
void failure(const std::string& cause) {
    if (cause == last_failure) return;
    last_failure = cause;
    log("error", cause);
}

std::string sha256(const void* data, size_t length) {
    unsigned char hash[32]{};
    const auto status = BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, static_cast<PUCHAR>(const_cast<void*>(data)), ULONG(length), hash, sizeof hash);
    if (status < 0) throw std::runtime_error("SHA-256 failed: " + std::to_string(status));
    std::string result;
    for (const auto byte : hash) {
        result += "0123456789abcdef"[byte >> 4];
        result += "0123456789abcdef"[byte & 15];
    }
    return result;
}
void prepare() {
    image = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    for (const auto& pin : game::pins)
        if (sha256(reinterpret_cast<const void*>(image + pin.rva), pin.length) != pin.sha256)
            throw std::runtime_error("This MT2.exe build is not supported. Better Quests stays off");
    const auto framework = GetModuleHandleW(L"MT2Framework.dll");
    const auto query = framework ? reinterpret_cast<MT2FW_MT2_QueryRoutesFn>(GetProcAddress(framework, "MT2FW_MT2_QueryRoutes")) : nullptr;
    if (!query) throw std::runtime_error("MT2 Mod Framework has no native routes");
    if (const auto result = query(host, MT2FW_MT2_ROUTES_VERSION, &routes, sizeof routes); result != MT2FW_MT2_OK) {
        routes = {};
        throw std::runtime_error("Native routes refused: " + std::to_string(result));
    }
}
void uninstall() {
    bool removed = false, stuck = false;
    for (auto& hook : hooks) {
        if (!hook.prepared) continue;
        MT2FW_MT2_RouteReceipt receipt{};
        receipt.size = sizeof receipt;
        if (const auto result = routes.hook_remove(routes.context, hook.target, &receipt); result != MT2FW_MT2_OK) {
            log("error", std::string("Removal of hook ") + hook.target + " refused: " + std::to_string(result) + " " + receipt.cause);
            stuck = true;
        } else {
            hook.prepared = hook.enabled = false;
            removed = true;
        }
    }
    if (removed && !stuck) log("info", "Better Quests is off");
}
bool installed() { return hooks[0].enabled; }
void install() {
    if (!routes.context) prepare();
    bool added = false;
    for (auto& hook : hooks) {
        if (hook.enabled) continue;
        MT2FW_MT2_RouteReceipt receipt{};
        receipt.size = sizeof receipt;
        auto result = MT2FW_MT2_OK;
        if (!hook.prepared) {
            result = routes.hook_prepare(routes.context, hook.target, hook.detour, &receipt);
            if (result == MT2FW_MT2_OK) {
                *hook.original = reinterpret_cast<void*>(receipt.trampoline);
                hook.prepared = true;
            }
        }
        if (result == MT2FW_MT2_OK) result = routes.hook_enable(routes.context, hook.target, &receipt);
        if (result != MT2FW_MT2_OK) {
            const std::string cause = receipt.cause;
            uninstall();
            throw std::runtime_error(std::string("Hook ") + hook.target + " refused: " + std::to_string(result) +
                                     (result == MT2FW_MT2_UNAVAILABLE ? ", install MT2 Mod Framework 0.9.4 or later " : " ") + cause);
        }
        hook.enabled = true;
        added = true;
    }
    if (added) log("info", "Better Quests is on");
}
bool singleplayer() {
    return request("patches.status", Json::object()).at("authority").at("api.time.set").at("allowed").get<bool>();
}

bool default_rewards(const void* quest) {
    return at<int32_t>(quest, game::quest_xp) == game::default_reward && at<int32_t>(quest, game::quest_gold) == game::default_reward;
}
// The generator picks targets only from the region of the giver, so the player chose every other target.
bool own_region(const void* quest) {
    const void* const goal = goal_of(quest);
    return goal && region_of(goal) == region_of(giver_of(quest));
}
void count() {
    counts = {};
    std::unordered_map<const void*, Names> regions;
    for (void* const quest : all_quests()) {
        ++counts.all;
        void* const giver = giver_of(quest);
        const void* const region = region_of(giver);
        if (!region || !default_rewards(quest) || !goal_of(quest)) continue;
        const auto [names, added] = regions.try_emplace(region);
        if (added) {
            names->second.region = text(region, game::region_name);
            for (auto& goal : goals_of(region))
                if (!goal.name.empty()) names->second.targets.push_back(std::move(goal.name));
        }
        const auto title = text(quest, game::name);
        if (is_random_title(title, names->second, goal_of(quest), false)) {
            ++counts.titles;
            counts.quests += own_region(quest);
        }
        if (own_region(quest) && is_random_title(title, names->second, goal_of(quest), true))
            counts.givers[at<uint64_t>(giver, game::uid)].push_back(quest);
    }
}
void plan(Change change, uint64_t only_giver = 0) {
    if (!jobs.empty()) return log("warn", "The last change is still running");
    finished = skipped = 0;
    if (change == Change::restore) {
        for (const auto& old : olds) jobs.push_back({old.quest, old.giver_uid, change});
    } else {
        for (void* const quest : all_quests()) {
            void* const giver = giver_of(quest);
            const auto uid = at<uint64_t>(giver, game::uid);
            if (!region_of(giver) || !default_rewards(quest) || !goal_of(quest) || (only_giver && uid != only_giver)) continue;
            if (change == Change::quests && !own_region(quest)) continue;
            jobs.push_back({quest, uid, change});
        }
    }
    log("info", std::to_string(jobs.size()) + " quests to check");
}
void refresh_tab(const void* giver) {
    if (void* const window = at<void*>(giver, game::npc_window)) reinterpret_cast<void (*)(void*)>(image + game::refresh_window)(window);
}
void apply_setup(void* quest, const Order& order, void* giver) {
    original_setup(quest, 1, order.goal, order.action, order.kills, giver);
}
bool restore(void* quest, void* giver, const Scene& scene) {
    const auto old = std::find_if(olds.begin(), olds.end(), [&](const Old& row) { return row.quest == quest; });
    if (old == olds.end()) return false;
    const auto row = *old;
    olds.erase(old);
    // The player changed the quest in the meantime.
    if (text(quest, game::name) != row.now) return false;
    if (row.goal && row.goal != goal_of(quest)) {
        const auto goal = std::find_if(scene.goals.begin(), scene.goals.end(), [&](const Goal& one) { return one.object == row.goal; });
        if (goal == scene.goals.end() || at<uint64_t>(row.goal, game::uid) != row.goal_uid) return false;
        apply_setup(quest, {row.goal, row.action, row.kills}, giver);
    }
    set_title(quest, row.title);
    return true;
}
bool improve(void* quest, void* giver, const Scene& scene, const Job& job, bool with_own) {
    const auto before = text(quest, game::name);
    if (!is_random_title(before, scene.names, goal_of(quest), with_own)) return false;
    Old old{quest, job.giver_uid, before, {}};
    if (job.change == Change::quests && own_region(quest)) {
        if (auto order = choose_goal(scene, giver, quest); order.goal) {
            void* const goal = goal_of(quest);
            const auto action = at<int32_t>(quest, game::quest_action), kills = at<int32_t>(quest, game::quest_kills);
            old.goal = goal;
            old.goal_uid = at<uint64_t>(goal, game::uid);
            old.action = action;
            old.kills = kills;
            // A hunt keeps the number of monsters it had.
            if (order.action == game::action_hunt && action == game::action_hunt && kills > 0) order.kills = kills;
            apply_setup(quest, order, giver);
        }
    }
    if (!write_title(quest, scene)) {
        log("warn", "No title fits the target of a quest. It keeps its title: " + before);
        set_title(quest, before);
        if (!old.goal) return false;
    }
    old.now = text(quest, game::name);
    const auto known = std::find_if(olds.begin(), olds.end(), [&](const Old& row) { return row.quest == quest && row.giver_uid == job.giver_uid; });
    if (known == olds.end() || known->now != before) {
        std::erase_if(olds, [&](const Old& row) { return row.quest == quest; });
        olds.push_back(std::move(old));
    } else {
        // The first state is the one to put back.
        if (!known->goal && old.goal) {
            known->goal = old.goal;
            known->goal_uid = old.goal_uid;
            known->action = old.action;
            known->kills = old.kills;
        }
        known->now = old.now;
    }
    return true;
}
bool tab_change = false;  // the running change came from the Quests tab, so it also replaces quests of this mod
void work() {
    // A few quests for each frame keep the game smooth in a big world.
    for (int i = 0; i < 2 && !jobs.empty(); ++i) {
        const auto job = jobs.front();
        jobs.pop_front();
        const auto living = all_quests();
        void* const giver = std::find(living.begin(), living.end(), job.quest) != living.end() ? giver_of(job.quest) : nullptr;
        bool done = false;
        if (giver && region_of(giver) && at<uint64_t>(giver, game::uid) == job.giver_uid) {
            const auto scene = scene_of(region_of(giver), job.quest);
            done = job.change == Change::restore ? restore(job.quest, giver, scene) : improve(job.quest, giver, scene, job, tab_change);
            if (done) refresh_tab(giver);
        } else if (job.change == Change::restore) {
            std::erase_if(olds, [&](const Old& row) { return row.quest == job.quest; });
        }
        ++(done ? finished : skipped);
        if (jobs.empty()) {
            log("info", std::to_string(finished) + " quests changed, " + std::to_string(skipped) + " quests left as they are");
            tab_change = false;
            next_count = 0;
        }
    }
}

// The window. Its state changes here take effect at the next update.
Json label(const std::string& value, const char* tone = "") { return {{"type", "text"}, {"text", value}, {"tone", tone}}; }
Json button(const std::string& id, const std::string& value, bool enabled) {
    return {{"type", "button"}, {"id", id}, {"text", value}, {"width", 420}, {"disabled", !enabled}};
}
std::string quests_text(size_t number) { return std::to_string(number) + (number == 1 ? " quest" : " quests"); }
Json page() {
    Json content = Json::array();
    if (!last_failure.empty()) content.push_back(label(last_failure, "error"));
    else if (!world_open) content.push_back(label("Load a world first.", "muted"));
    else if (blocked) content.push_back(label("Better Quests is off in co-op sessions.", "muted"));
    if (!content.empty()) return content;
    const bool idle = jobs.empty();
    content.push_back(label("Random quests in this world", "heading"));
    content.push_back(label(!counts.all ? std::string("This world has no quests yet.")
                            : counts.titles ? std::to_string(counts.titles) + " of " + quests_text(counts.all) + " still have a random title from the game."
                                            : "No quest has a random title from the game.",
                            counts.titles ? "" : "muted"));
    if (!idle) content.push_back(label(quests_text(jobs.size()) + " left to check...", "muted"));
    if (counts.titles) {
        content.push_back({{"type", "separator"}});
        content.push_back(button("titles", "New titles for " + quests_text(counts.titles), idle));
        content.push_back(label("Targets stay as they are.", "muted"));
        content.push_back(button("quests", "New targets and titles for " + quests_text(counts.quests), idle && counts.quests));
        content.push_back(label("Leaves out quests that lead to another region.", "muted"));
    }
    if (!olds.empty()) {
        content.push_back({{"type", "separator"}});
        content.push_back(button("restore", "Put " + quests_text(olds.size()) + " back", idle));
        content.push_back(label("Possible until you leave this world.", "muted"));
    }
    return content;
}
void click(const std::string& id) {
    tab_change = false;
    if (id == "titles") plan(Change::titles);
    else if (id == "quests") plan(Change::quests);
    else if (id == "restore") plan(Change::restore);
    else log("warn", "Unknown button " + id);
}
// One button in the Quests tab of the game, for the quest giver that the player looks at.
void quests_tab() {
    if (!tab_rows) return;
    try {
        const auto shown = request("ui.rows", {{"place", tab}, {"rows", tab_state}});
        if (!shown.at("available").get<bool>()) {
            tab_rows = false;
            return log("warn", "The Quests tab of the game differs. Open Better Quests from the Mods window.");
        }
        const bool visible = shown.at("visible").get<bool>();
        if (visible && !tab_visible) next_count = 0;
        tab_visible = visible;
        if (!visible) return;
        const auto uid = std::stoull(shown.at("uid").get<std::string>());
        const auto own = counts.givers.find(uid);
        const auto number = own == counts.givers.end() ? size_t(0) : own->second.size();
        const bool usable_now = !blocked && installed() && number;
        tab_state["replace"] = {{"visible", usable_now}, {"disabled", !jobs.empty()},
                                {"text", number == 1 ? std::string("Replace 1 random quest") : "Replace " + std::to_string(number) + " random quests"}};
        if (!usable_now || shown.at("clicked").empty() || !jobs.empty()) return;
        tab_change = true;
        plan(Change::quests, uid);
    } catch (const std::exception& error) {
        tab_rows = false;
        log("error", std::string("Quests tab: ") + error.what());
    }
}
void MT2FW_CALL on_render(void*, const char*, size_t) {
    if (world_open) quests_tab();
    try {
        if (request("ui.app", {{"id", "main"}, {"title", "Better Quests"}}).at("open_requested").get<bool>()) {
            window_open = true;
            next_count = 0;
        }
        if (!window_open) return;
        const auto result = request("ui.document", {{"document", {{"id", "main"}, {"title", "Better Quests"}, {"width", 560}, {"height", 420},
                                                                  {"content", {{"type", "panel"}, {"id", "root"}, {"children", page()}}}}}});
        window_open = result.at("open").get<bool>();
        for (const auto& id : result.value("clicked", Json::array())) click(id.get<std::string>());
    } catch (const std::exception& error) {
        window_open = false;
        failure(std::string("Window: ") + error.what());
    }
}
void MT2FW_CALL on_update(void*, const char*, size_t) {
    for (const auto& [level, message] : std::exchange(reports, {})) log(level, message);
    const auto now = GetTickCount64();
    if (!world_open) return;
    try {
        if (now >= next_check) {
            next_check = now + 500;
            blocked = !singleplayer();
            if (blocked) {
                jobs.clear();
                return uninstall();
            }
            hunts = request("config.get", {{"key", "hunts"}}).get<double>() / 100.0;
            install();
            last_failure.clear();
        }
        if (!installed()) return;
        if (!jobs.empty()) return work();
        // Only the window and the Quests tab show the numbers.
        if (now < next_count || (!window_open && !tab_visible)) return;
        next_count = now + 1000;
        count();
    } catch (const std::exception& error) {
        jobs.clear();
        next_check = now + 5000;
        failure(error.what());
    }
}
void close_world() {
    world_open = false;
    uninstall();
    jobs.clear();
    olds.clear();
    counts = {};
}
void MT2FW_CALL on_world_leave(void*, const char*, size_t) { close_world(); }
void MT2FW_CALL on_world_ready(void*, const char*, size_t) {
    last_failure.clear();
    tab_rows = tab_added;
    tab_state = Json::object();
    tab_state["replace"]["visible"] = false;
    tab_visible = false;
    next_check = next_count = 0;
    world_open = true;
}
void unsubscribe() {
    for (auto& subscription : subscriptions)
        if (subscription) host->unsubscribe(host->context, std::exchange(subscription, 0));
}
}
}

extern "C" MT2FW_EXPORT int MT2FW_CALL MT2FW_PluginQuery(MT2FW_PluginInfo* info) {
    if (!info || info->size < sizeof *info || info->abi_version != MT2FW_ABI_VERSION) return 0;
    info->id = better::mod_id;
    info->version = BETTER_QUESTS_VERSION;
    return 1;
}
extern "C" MT2FW_EXPORT int MT2FW_CALL MT2FW_PluginLoad(const MT2FW_Host* api) {
    using namespace better;
    if (!api || api->size < sizeof *api || api->abi_version != MT2FW_ABI_VERSION) return 0;
    host = api;
    try {
        random.seed(std::random_device{}());
        request("config.define", {{"key", "hunts"}, {"schema", {{"type", "integer"}, {"default", 50}, {"min", 0}, {"max", 100},
                                                                {"label", "Hunts among new random quests (percent)"}}}});
        const Json replace = {{"id", "replace"}, {"type", "button"}, {"text", "Replace random quests"}};
        tab_added = request("ui.add_rows", {{"place", tab}, {"rows", Json::array({replace})}}).get<bool>();
        if (!tab_added) log("warn", "Other mods use all rows of the Quests tab. Open Better Quests from the Mods window.");
        subscriptions[0] = host->subscribe(host->context, "update", on_update, nullptr);
        subscriptions[1] = host->subscribe(host->context, "render", on_render, nullptr);
        subscriptions[2] = host->subscribe(host->context, "world_ready", on_world_ready, nullptr);
        subscriptions[3] = host->subscribe(host->context, "world_leave", on_world_leave, nullptr);
        for (const auto subscription : subscriptions)
            if (!subscription) throw std::runtime_error("Event subscription failed");
        return 1;
    } catch (const std::exception& error) {
        failure(std::string("Load: ") + error.what());
        unsubscribe();
        host = nullptr;
        return 0;
    }
}
extern "C" MT2FW_EXPORT void MT2FW_CALL MT2FW_PluginShutdown() {
    using namespace better;
    if (!host) return;
    unsubscribe();
    uninstall();
    host = nullptr;
}
