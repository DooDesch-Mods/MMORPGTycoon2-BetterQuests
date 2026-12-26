#include "../src/rules.h"
#include <cstdio>
#include <set>

static int failures = 0;
static void check(bool value, const std::string& what) {
    if (value) return;
    ++failures;
    std::printf("failed: %s\n", what.c_str());
}

int main() {
    using namespace better;
    Random random(7);

    // Every title fits into the input field of the game, also with a long name, and is recognized again.
    const Names names{{"Stickyb the Enlightened", "Ande", "The Prancing Pony"}, "Songglade Marsh"};
    for (int number = 0; number <= int(Kind::other); ++number) {
        const auto kind = Kind(number);
        const auto kind_name = "kind " + std::to_string(number);
        for (const auto& name : names.targets) {
            const auto options = titles(kind, name, names.region);
            check(options.size() >= 2, kind_name + " has titles for " + name);
            for (const auto& title : options) {
                check(title.size() <= longest_title, "length of " + title);
                check(from_mod(title, names), "own title " + title);
                check(!from_game(title, names), "the game writes the same title: " + title);
            }
        }
        check(titles(kind, {}, {}).size() >= 1, kind_name + " has a title without names");
        for (const auto pattern : templates(kind))
            check(!compose(pattern, "Ande", "Westmoon").empty(), "a title that is always too long: " + std::string(pattern));
    }
    check(titles(Kind::inn, "The Prancing Pony", "Westmoon").front() == "Visit The Prancing Pony", "a named building appears in the title");
    check(!usable("{building_variant_inn_boat_displayname} #1"), "a key of the language files is no name");
    check(compose("Talk to @", "{npc}", "").empty(), "a title never holds a key");

    check(from_game("Locate a moldy plum", names), "a fetch title of the game");
    check(from_game("Bash the {monstertypename}s", names), "a hunt title of the game");
    check(from_game("Debate Ande", names) && from_game(" Ande", names), "an elite title of the game");
    check(!from_game("Defeat Mother for the sword", names), "a title of the player that starts like one of the game");
    check(!from_game("Get me some crocodile leather", names) && !from_mod("Get me some crocodile leather", names), "a title of the player");
    check(!from_mod("Meet me at the docks", names), "a title of the player that starts like one of this mod");

    std::map<std::string, int> used{{"a", 1}, {"b", 0}, {"c", 2}};
    for (int i = 0; i < 20; ++i) check(pick_title({"a", "b", "c"}, used, random) == "b", "the least used title wins");
    check(pick_title({}, used, random).empty(), "no title without options");

    check(choose({}, {}, 0.5, random) == -1, "an empty region offers nothing");
    check(choose({{Kind::inn, 10, 1, 0, true}, {Kind::graveyard}, {Kind::travel}, {Kind::guard}}, {}, 0.5, random) == -1,
          "taken targets and places without a use are left out");

    // A giver in a full region gets five different targets of several kinds.
    std::vector<Candidate> region{{Kind::hunt, 100, 1}, {Kind::hunt, 200, 2}, {Kind::hunt, 900, 3}, {Kind::elite, 300, 2}, {Kind::inn, 50}, {Kind::inn, 60},
                                  {Kind::shop, 70}, {Kind::blacksmith, 80}, {Kind::tavern, 90}, {Kind::landmark, 400}, {Kind::giver, 40}, {Kind::giver, 500},
                                  {Kind::scenery, 20}, {Kind::scenery, 30}};
    int fights = 0, quests = 0, near_hunts = 0, far_hunts = 0;
    for (int round = 0; round < 400; ++round) {
        auto left = region;
        Giver giver;
        std::set<int> seen;
        for (int slot = 0; slot < 5; ++slot) {
            const int chosen = choose(left, giver, 0.5, random);
            check(chosen >= 0 && seen.insert(chosen).second, "a new target for each quest");
            if (chosen < 0) break;
            auto& target = left[size_t(chosen)];
            check(target.kind != Kind::scenery, "scenery only when nothing better is left");
            check(target.kind != Kind::elite || slot >= 2, "an elite monster comes late");
            if (target.kind == Kind::inn) check(std::count(giver.quests.begin(), giver.quests.end(), Kind::inn) == 0, "one bed for each giver");
            target.taken = true;
            giver.quests.push_back(target.kind);
            if (is_fight(target.kind)) giver.level = std::max(giver.level, target.level);
            fights += is_fight(target.kind);
            near_hunts += chosen == 0;
            far_hunts += chosen == 2;
            ++quests;
        }
    }
    check(fights * 100 > quests * 40 && fights * 100 < quests * 60, "about half of the quests are fights");
    check(near_hunts > far_hunts, "near targets are more likely");

    for (int i = 0; i < 100; ++i) {
        check(is_fight(region[size_t(choose(region, {}, 1, random))].kind), "only fights");
        check(!is_fight(region[size_t(choose(region, {}, 0, random))].kind), "no fights");
        check(choose({{Kind::hunt, 100, 1}}, {}, 0, random) == 0, "the only target, whatever the setting");
        check(choose({{Kind::scenery, 100}}, {}, 1, random) == 0, "scenery is better than nothing");
    }
    int fresh = 0;
    for (int i = 0; i < 300; ++i) fresh += choose({{Kind::hunt, 100, 1, 4}, {Kind::hunt, 100, 1, 0}}, {}, 1, random);
    check(fresh > 250, "targets without quests are more likely");
    if (!failures) std::printf("ok\n");
    return failures;
}
