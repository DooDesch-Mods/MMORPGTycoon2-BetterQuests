// Picks targets and titles for random quests. Knows nothing about the game, so the tests can run it alone.
#pragma once
#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace better {

enum class Kind {
    hunt, elite,                                          // fights
    inn, shop, tavern, blacksmith, potions, trinkets,     // services
    landmark, dungeon,                                    // sights
    giver, trainer, guard,                                // characters
    scenery, graveyard, start, travel, other              // places without a use for a quest
};
constexpr bool is_fight(Kind kind) { return kind == Kind::hunt || kind == Kind::elite; }
constexpr bool is_service(Kind kind) { return kind >= Kind::inn && kind <= Kind::trinkets; }

struct Candidate {
    Kind kind = Kind::other;
    float distance = 0;  // from the quest giver, in units of the game
    int level = 0;       // lowest level of the target
    int uses = 0;        // quests of the region that already lead there
    bool taken = false;  // the quest giver already sends its visitors there
};
struct Giver {
    std::vector<Kind> quests;  // targets of the quests it has
    int level = 0;             // highest level among its fights
};

using Random = std::mt19937;
inline double roll(Random& random) { return double(random()) / 4294967296.0; }

inline double weight(const Candidate& candidate, const Giver& giver) {
    double value = 1.0 / (1.0 + double(candidate.distance) / 300.0);
    value /= double(1 + candidate.uses) * double(1 + candidate.uses);
    if (is_fight(candidate.kind) && giver.level > 0)
        value *= candidate.level >= giver.level ? 1.0 / double(1 + candidate.level - giver.level) : 0.3;
    return value;
}
inline int draw(const std::vector<Candidate>& all, const std::vector<int>& from, const Giver& giver, Random& random) {
    double sum = 0;
    for (const int i : from) sum += weight(all[size_t(i)], giver);
    double left = roll(random) * sum;
    for (const int i : from)
        if ((left -= weight(all[size_t(i)], giver)) < 0) return i;
    return from.empty() ? -1 : from.back();
}

// The target for the next quest of a giver, or -1 when the region has nothing new to offer.
// `hunts` is the wanted share of fights, from 0 to 1.
inline int choose(const std::vector<Candidate>& all, const Giver& giver, double hunts, Random& random) {
    std::vector<int> monsters, elites, services, sights, talks, rest;
    for (size_t i = 0; i < all.size(); ++i) {
        const auto kind = all[i].kind;
        if (all[i].taken) continue;
        if (kind == Kind::hunt) monsters.push_back(int(i));
        else if (kind == Kind::elite) elites.push_back(int(i));
        else if (kind == Kind::landmark || kind == Kind::dungeon) sights.push_back(int(i));
        else if (kind == Kind::giver || kind == Kind::trainer) talks.push_back(int(i));
        else if (kind == Kind::scenery) rest.push_back(int(i));
        else if (is_service(kind)) {
            // A second bed or a second weapon from the same giver helps nobody.
            const bool offered = std::find(giver.quests.begin(), giver.quests.end(), kind) != giver.quests.end();
            (offered ? rest : services).push_back(int(i));
        }
    }
    const bool fights = !monsters.empty() || !elites.empty();
    const bool visits = !services.empty() || !sights.empty() || !talks.empty();
    const auto fought = std::count_if(giver.quests.begin(), giver.quests.end(), is_fight);
    double chance = std::clamp(hunts, 0.0, 1.0);
    if (chance > 0 && chance < 1 && !giver.quests.empty())
        chance = std::clamp(chance + (chance - double(fought) / double(giver.quests.size())) * 0.8, 0.1, 0.9);

    if (fights && (roll(random) < chance || (!visits && (chance > 0 || rest.empty())))) {
        const bool met = std::find(giver.quests.begin(), giver.quests.end(), Kind::elite) != giver.quests.end();
        // An elite monster is a finale: not among the first two quests, and one for each giver.
        const bool finale = !elites.empty() && !met && giver.quests.size() >= 2 && roll(random) < 0.35;
        return draw(all, finale || monsters.empty() ? elites : monsters, giver, random);
    }
    if (!visits) return draw(all, rest, giver, random);
    const double service = services.empty() ? 0 : 5, sight = sights.empty() ? 0 : 2, talk = talks.empty() ? 0 : 2;
    const double group = roll(random) * (service + sight + talk);
    return draw(all, group < service ? services : group < service + sight ? sights : talks, giver, random);
}

// Titles. The input field of the game takes 32 characters, so no title is longer than that.
// '*' stands for the monster of the target, '@' for the name of the target and '#' for the region.
constexpr size_t longest_title = 32;
constexpr std::string_view monster_placeholder = "{monstertypename}";  // the game fills it with the singular

inline const std::vector<std::string_view>& templates(Kind kind) {
    using List = std::vector<std::string_view>;
    static const List hunt{
        "Thin out the *s", "The * problem", "Too many *s", "*s at the gate", "No more *s", "A bounty on *s", "* season", "Beware of *s",
        "*s on the loose", "Save us from *s", "These *s must go", "*s scare me", "I can hear *s", "*s ate my lunch", "*s stole my hat",
        "No *s in town", "Keep the *s away", "Who let *s in?", "One * too many", "Fewer *s, please", "* trouble", "Not another *!"};
    static const List elite{
        "Defeat @", "Bring down @", "@ must fall", "Wanted: @", "The legend of @", "@ is back", "Face @", "Hunt down @", "Beware of @",
        "The bounty on @", "Nobody beats @", "Who is afraid of @?", "A worthy opponent", "Not your average monster"};
    static const List inn{
        "Rest at the inn", "A warm bed for the night", "Find a place to sleep", "Get some sleep", "Dinner at the inn",
        "A roof over your head", "Sleep well in #", "You look tired", "A pillow for a tired hero"};
    static const List shop{
        "Empty your pockets", "Sell what you found", "Make room in your bags", "Turn loot into gold", "Loot for the market",
        "Trade day in #", "The shop buys anything", "Your bags look heavy"};
    static const List tavern{
        "One drink at the tavern", "Rumours at the tavern", "Settle my tab at the tavern", "A song at the tavern",
        "Find my cousin at the tavern", "The best stew in #", "Gossip over a pint", "The drinks are on me"};
    static const List blacksmith{
        "A better blade", "Fresh from the forge", "Sharper than before", "Get a proper weapon", "The smith owes me a favour",
        "Arm yourself", "The forge of #", "You call that a weapon?"};
    static const List potions{
        "Something for the road", "Stock up on potions", "A bottle for emergencies", "Potions before glory",
        "The best brew in #", "Better safe than sorry", "Red ones heal, right?"};
    static const List trinkets{
        "Something shiny", "A gift for my aunt", "Lucky charm wanted", "Trinkets and treasures", "A souvenir from #",
        "I lost my ring", "Jewellery for a hero"};
    static const List landmark{
        "The pride of #", "The view is worth it", "Everyone should see this", "See the sights of #", "Legends of #",
        "A postcard from #", "Take in the view", "A sight worth the walk"};
    static const List dungeon{
        "What lurks in the dark?", "Listen at the dungeon door", "The dungeon of #", "Scout the dungeon",
        "Something stirs below", "Is the dungeon still closed?"};
    static const List character{
        "Talk to @", "A word with @", "Ask @ for help", "A letter for @", "Say hello to @", "@ needs help", "News for @", "A gift for @",
        "Check on @", "Meet @", "A message for @", "@ knows more", "Talk to a friend of mine"};
    static const List trainer{
        "Learn from @", "A lesson from @", "Train with @", "Meet @", "Show @ your skills", "Time for some training"};
    static const List guard{
        "Report to @", "Talk to @", "A word with @", "Help @ on duty", "Meet @", "Report to the guard"};
    static const List scenery{
        "Take a look around", "Something caught my eye", "A walk through #", "A parcel to deliver", "Go and see for yourself",
        "Look in on a neighbour", "A nice spot in #", "Knock on the door", "I left something there", "Someone is waiting"};
    static const List graveyard{
        "Pay your respects", "Flowers for the grave", "A quiet moment in #", "Remember the fallen", "Know where you wake up"};
    static const List start{"Back to where it began", "Welcome the newcomers", "Greet the new faces of #"};
    static const List travel{
        "Find a faster way", "The quickest way out of #", "See the world", "Ask about the next trip", "Too far to walk"};
    // For a building that the player gave a name.
    static const List named{"Visit @", "Go to @", "See you at @", "News from @", "A parcel for @", "I heard about @"};
    switch (kind) {
        case Kind::hunt: return hunt;
        case Kind::elite: return elite;
        case Kind::inn: return inn;
        case Kind::shop: return shop;
        case Kind::tavern: return tavern;
        case Kind::blacksmith: return blacksmith;
        case Kind::potions: return potions;
        case Kind::trinkets: return trinkets;
        case Kind::landmark: return landmark;
        case Kind::dungeon: return dungeon;
        case Kind::giver: return character;
        case Kind::trainer: return trainer;
        case Kind::guard: return guard;
        case Kind::graveyard: return graveyard;
        case Kind::start: return start;
        case Kind::travel: return travel;
        case Kind::other: return named;
        default: return scenery;
    }
}
constexpr bool is_building(Kind kind) { return !is_fight(kind) && kind != Kind::giver && kind != Kind::trainer && kind != Kind::guard; }

// A name from the game that a title can hold: names in braces are keys of the language files.
inline bool usable(std::string_view name) { return !name.empty() && name.find_first_of("{}#@*") == std::string_view::npos; }

// The finished title, or nothing when a name is missing or the title would be too long.
inline std::string compose(std::string_view pattern, std::string_view name, std::string_view region) {
    std::string result;
    for (const char letter : pattern) {
        const auto part = letter == '*' ? monster_placeholder : letter == '@' ? name : letter == '#' ? region : std::string_view(&letter, 1);
        if ((letter == '@' || letter == '#') && !usable(part)) return {};
        result += part;
    }
    return result.size() <= longest_title ? result : std::string();
}
inline std::vector<std::string> titles(Kind kind, std::string_view name, std::string_view region) {
    std::vector<std::string> result;
    const auto add = [&](const std::vector<std::string_view>& patterns) {
        for (const auto pattern : patterns)
            if (auto title = compose(pattern, name, region); !title.empty()) result.push_back(std::move(title));
    };
    if (is_building(kind) && usable(name)) add(templates(Kind::other));
    if (result.empty()) add(templates(kind == Kind::other ? Kind::scenery : kind));
    return result;
}
// Takes one of the titles that the region uses least.
inline std::string pick_title(const std::vector<std::string>& options, const std::map<std::string, int>& used, Random& random) {
    std::vector<const std::string*> best;
    int fewest = 0;
    for (const auto& option : options) {
        const auto found = used.find(option);
        const int count = found == used.end() ? 0 : found->second;
        if (best.empty() || count < fewest) {
            best.clear();
            fewest = count;
        }
        if (count == fewest) best.push_back(&option);
    }
    return best.empty() ? std::string() : *best[size_t(roll(random) * double(best.size()))];
}

// The names a generated title can hold in one region.
struct Names {
    std::vector<std::string> targets;  // elite monsters, characters and named buildings
    std::string region;
};
inline bool contains(const std::vector<std::string>& list, std::string_view value) { return std::find(list.begin(), list.end(), value) != list.end(); }

// A title that the generator of the game writes, by its own word lists.
inline bool from_game(std::string_view title, const Names& names) {
    static constexpr std::string_view fetch[]{"Find ", "Locate ", "Search for ", "Bring me ", "Discover "};
    static constexpr std::string_view things[]{"my watch", "my shoes", "my left sock", "the town council", "the king", "the princess",
                                               "a moldy plum", "beer", "more beer", "even more beer", "a sausage", "the letter"};
    static constexpr std::string_view hunt[]{"Fight", "Kill", "Cull", "Massacre", "Defeat", "Brutalise", "Waste", "Destroy", "Thin", "Bash"};
    static constexpr std::string_view confront[]{"Confront", "Investigate", "Interrogate", "Defeat", "Destroy", "Beat",
                                                 "Interview", "Debate", "Strongarm", "Intimidate", ""};
    for (const auto verb : fetch)
        if (title.starts_with(verb) && std::find(std::begin(things), std::end(things), title.substr(verb.size())) != std::end(things)) return true;
    for (const auto verb : hunt)
        if (title.starts_with(verb) && title.substr(verb.size()) == " the {monstertypename}s") return true;
    for (const auto verb : confront)
        if (title.starts_with(verb) && title.size() > verb.size() && title[verb.size()] == ' ' && contains(names.targets, title.substr(verb.size() + 1)))
            return true;
    return false;
}
// A title from the lists above.
inline bool from_mod(std::string_view title, const Names& names) {
    for (int kind = 0; kind <= int(Kind::other); ++kind)
        for (const auto pattern : templates(Kind(kind))) {
            const auto slot = pattern.find('@');
            if (slot == std::string_view::npos) {
                if (compose(pattern, {}, names.region) == title) return true;
                continue;
            }
            const auto head = pattern.substr(0, slot), tail = pattern.substr(slot + 1);
            if (title.size() > head.size() + tail.size() && title.starts_with(head) && title.ends_with(tail) &&
                contains(names.targets, title.substr(head.size(), title.size() - head.size() - tail.size())))
                return true;
        }
    return false;
}

}
