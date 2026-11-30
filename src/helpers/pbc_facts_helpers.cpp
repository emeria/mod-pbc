#include "pbc_facts_helpers.h"
#include "pbc_utils.h"
#include "pbc_locales.h"
#include "pbc_quest_helpers.h"
#include "pbc_log.h"

#include "Player.h"
#include "Creature.h"
#include "Group.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "Map.h"
#include "ObjectMgr.h"
#include "QuestDef.h"
#include "SharedDefines.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
struct BossNote
{
    uint32_t    entry = 0;
    uint32_t    order = 0;
    std::string name;
    std::string note;
};

struct InstanceBossState
{
    std::unordered_set<uint32_t> killed;
    std::unordered_set<uint32_t> announced;
    uint32_t aheadEntry = 0;    // the living boss the party last came close to
};

// Guards the three containers below.  Never held while calling into the game.
std::mutex s_factsMutex;
std::unordered_map<uint32_t, std::vector<BossNote>> s_notesByMap;   // map id -> notes in order
std::unordered_map<uint64_t, InstanceBossState> s_instances;        // InstanceKey -> state

uint64_t InstanceKey(uint32_t mapId, uint32_t instanceId)
{
    return (static_cast<uint64_t>(mapId) << 32) | instanceId;
}

std::string FactsTrim(const std::string& s)
{
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

bool FactsParseNumber(const std::string& s, uint32_t& out)
{
    if (s.empty()) return false;
    char* end = nullptr;
    unsigned long v = std::strtoul(s.c_str(), &end, 10);
    if (end == s.c_str() || *end != '\0') return false;
    out = static_cast<uint32_t>(v);
    return true;
}

// "a", "a and b", "a, b and c"
std::string FactsJoinList(const std::vector<std::string>& items)
{
    std::string s;
    for (size_t i = 0; i < items.size(); ++i)
    {
        if (i > 0 && i == items.size() - 1)
            s += PBC_Localize(" and ");
        else if (i > 0)
            s += ", ";
        s += items[i];
    }
    return s;
}

struct GearSlot
{
    uint8       slot;
    const char* name;
};

const GearSlot kGearSlots[] = {
    { EQUIPMENT_SLOT_HEAD,      "head" },
    { EQUIPMENT_SLOT_NECK,      "neck" },
    { EQUIPMENT_SLOT_SHOULDERS, "shoulders" },
    { EQUIPMENT_SLOT_BACK,      "back" },
    { EQUIPMENT_SLOT_CHEST,     "chest" },
    { EQUIPMENT_SLOT_WRISTS,    "wrists" },
    { EQUIPMENT_SLOT_HANDS,     "hands" },
    { EQUIPMENT_SLOT_WAIST,     "waist" },
    { EQUIPMENT_SLOT_LEGS,      "legs" },
    { EQUIPMENT_SLOT_FEET,      "feet" },
    { EQUIPMENT_SLOT_FINGER1,   "first ring" },
    { EQUIPMENT_SLOT_FINGER2,   "second ring" },
    { EQUIPMENT_SLOT_TRINKET1,  "first trinket" },
    { EQUIPMENT_SLOT_TRINKET2,  "second trinket" },
    { EQUIPMENT_SLOT_MAINHAND,  "main hand" },
    { EQUIPMENT_SLOT_OFFHAND,   "off hand" },
    { EQUIPMENT_SLOT_RANGED,    "ranged" },
};

std::string GearSlotName(uint8 slot)
{
    for (const GearSlot& gs : kGearSlots)
        if (gs.slot == slot)
            return PBC_Localize(gs.name);
    return PBC_Localize("gear");
}

std::string ItemNameOf(ItemTemplate const* tmpl)
{
    std::string name = PBC_GetItemName(tmpl->ItemId);
    if (name.empty())
        name = tmpl->Name1;
    return name;
}
} // namespace

// ---------------------------------------------------------------------------
// Boss notes
// ---------------------------------------------------------------------------

uint32_t PBC_LoadBossNotes(const std::string& path)
{
    std::unordered_map<uint32_t, std::vector<BossNote>> notes;
    uint32_t count = 0;

    if (!path.empty())
    {
        std::ifstream in(PBC_PathFromUtf8(path));
        if (!in.is_open())
        {
            PBC_Log(PBC_LogLevel::PBC_WARNING, "Boss notes file '{}' could not be opened. No boss notes loaded.", path);
        }
        else
        {
            std::string line;
            uint32_t lineNo = 0;
            while (std::getline(in, line))
            {
                ++lineNo;
                // UTF-8 byte order mark
                if (lineNo == 1 && line.size() >= 3 && line.compare(0, 3, "\xEF\xBB\xBF") == 0)
                    line.erase(0, 3);

                line = FactsTrim(line);
                if (line.empty() || line[0] == '#')
                    continue;

                std::vector<std::string> fields;
                size_t start = 0;
                while (fields.size() < 4)
                {
                    size_t bar = line.find('|', start);
                    if (bar == std::string::npos)
                        break;
                    fields.push_back(FactsTrim(line.substr(start, bar - start)));
                    start = bar + 1;
                }
                fields.push_back(FactsTrim(line.substr(start)));

                uint32_t mapId = 0;
                BossNote note;
                if (fields.size() != 5 || !FactsParseNumber(fields[0], mapId) || !FactsParseNumber(fields[1], note.entry) ||
                    !FactsParseNumber(fields[2], note.order) || fields[3].empty())
                {
                    PBC_Log(PBC_LogLevel::PBC_WARNING,
                            "Boss notes line {} skipped: expected 'map id | creature entry | order | boss name | note'.",
                            lineNo);
                    continue;
                }

                note.name = fields[3];
                note.note = fields[4];
                notes[mapId].push_back(std::move(note));
                ++count;
            }
        }
    }

    for (auto& entry : notes)
    {
        std::vector<BossNote>& list = entry.second;
        std::stable_sort(list.begin(), list.end(),
                         [](const BossNote& a, const BossNote& b) { return a.order < b.order; });
    }

    std::lock_guard<std::mutex> lock(s_factsMutex);
    s_notesByMap = std::move(notes);
    return count;
}

void PBC_NoteBossKilled(Creature* killed)
{
    if (!PBC_PTR_VALID(killed)) return;

    Map* map = killed->FindMap();
    if (!map || !map->IsDungeon()) return;

    uint32_t entry = killed->GetEntry();

    std::lock_guard<std::mutex> lock(s_factsMutex);
    auto notesIt = s_notesByMap.find(map->GetId());
    if (notesIt == s_notesByMap.end()) return;

    for (const BossNote& note : notesIt->second)
    {
        if (note.entry != entry) continue;

        // Instance ids are never reused while the server runs, so this only
        // grows by one small entry per dungeon run.
        if (s_instances.size() > 1000)
            s_instances.clear();

        InstanceBossState& state = s_instances[InstanceKey(map->GetId(), map->GetInstanceId())];
        state.killed.insert(entry);
        if (state.aheadEntry == entry)
            state.aheadEntry = 0;
        return;
    }
}

bool PBC_FindBossAhead(Player* anchor, float range, std::string& bossName)
{
    if (!PBC_PTR_VALID(anchor) || !anchor->IsInWorld()) return false;

    Map* map = anchor->FindMap();
    if (!map || !map->IsDungeon()) return false;

    uint64_t key = InstanceKey(map->GetId(), map->GetInstanceId());

    // Copy what is still open, so the grid searches run without the lock.
    std::vector<BossNote> open;
    {
        std::lock_guard<std::mutex> lock(s_factsMutex);
        auto notesIt = s_notesByMap.find(map->GetId());
        if (notesIt == s_notesByMap.end()) return false;

        auto stateIt = s_instances.find(key);
        for (const BossNote& note : notesIt->second)
            if (stateIt == s_instances.end() || !stateIt->second.killed.count(note.entry))
                open.push_back(note);
    }

    for (const BossNote& note : open)
    {
        if (Creature* boss = anchor->FindNearestCreature(note.entry, range, true))
        {
            if (boss->IsInCombat())
                continue;

            std::lock_guard<std::mutex> lock(s_factsMutex);
            InstanceBossState& state = s_instances[key];
            state.aheadEntry = note.entry;
            if (state.announced.insert(note.entry).second)
            {
                bossName = note.name;
                return true;
            }
        }
        else if (anchor->FindNearestCreature(note.entry, range, false))
        {
            std::lock_guard<std::mutex> lock(s_factsMutex);
            InstanceBossState& state = s_instances[key];
            state.killed.insert(note.entry);
            if (state.aheadEntry == note.entry)
                state.aheadEntry = 0;
        }
    }

    return false;
}

// ---------------------------------------------------------------------------
// Fact builders
// ---------------------------------------------------------------------------

std::string PBC_BuildDungeonFactsStr(Player* bot)
{
    if (!PBC_PTR_VALID(bot)) return "";

    Map* map = bot->FindMap();
    if (!map || !map->IsDungeon()) return "";

    char const* mapName = map->GetMapName();
    if (!mapName || !*mapName) return "";

    std::string out = PBC_Localize("You are inside the dungeon {0}.", std::string(mapName));

    BossNote next;
    bool found = false;
    bool ahead = false;
    {
        std::lock_guard<std::mutex> lock(s_factsMutex);
        auto notesIt = s_notesByMap.find(map->GetId());
        if (notesIt != s_notesByMap.end())
        {
            auto stateIt = s_instances.find(InstanceKey(map->GetId(), map->GetInstanceId()));
            const InstanceBossState* state = stateIt != s_instances.end() ? &stateIt->second : nullptr;

            if (state && state->aheadEntry && !state->killed.count(state->aheadEntry))
            {
                for (const BossNote& note : notesIt->second)
                {
                    if (note.entry != state->aheadEntry) continue;
                    next = note;
                    found = true;
                    ahead = true;
                    break;
                }
            }

            if (!found)
            {
                for (const BossNote& note : notesIt->second)
                {
                    if (state && state->killed.count(note.entry)) continue;
                    next = note;
                    found = true;
                    break;
                }
            }
        }
    }

    if (found)
    {
        out += " ";
        out += ahead ? PBC_Localize("The boss {0} is just ahead.", next.name)
                     : PBC_Localize("The next boss is {0}.", next.name);
        if (!next.note.empty())
        {
            out += " ";
            out += PBC_Localize("What your party knows about fighting {0}: {1}", next.name, next.note);
        }
    }

    return out;
}

std::string PBC_BuildGearFactsStr(Player* bot)
{
    if (!PBC_PTR_VALID(bot)) return "";

    struct Weak
    {
        uint32_t    itemLevel;
        std::string text;
    };
    std::vector<Weak> slots;

    Item* mainHand = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND);
    bool twoHanded = mainHand && mainHand->GetTemplate() &&
                     mainHand->GetTemplate()->InventoryType == INVTYPE_2HWEAPON;

    for (const GearSlot& gs : kGearSlots)
    {
        // An empty off hand or ranged slot is normal for many classes.
        bool optional = gs.slot == EQUIPMENT_SLOT_OFFHAND || gs.slot == EQUIPMENT_SLOT_RANGED;
        if (gs.slot == EQUIPMENT_SLOT_OFFHAND && twoHanded)
            continue;

        Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, gs.slot);
        ItemTemplate const* tmpl = item ? item->GetTemplate() : nullptr;
        if (!tmpl)
        {
            if (!optional)
                slots.push_back({ 0, PBC_Localize("{0} (nothing equipped)", PBC_Localize(gs.name)) });
            continue;
        }

        slots.push_back({ tmpl->ItemLevel,
                          PBC_Localize("{0} ({1}, item level {2})", PBC_Localize(gs.name), ItemNameOf(tmpl),
                                       std::to_string(tmpl->ItemLevel)) });
    }

    if (slots.empty()) return "";

    std::stable_sort(slots.begin(), slots.end(),
                     [](const Weak& a, const Weak& b) { return a.itemLevel < b.itemLevel; });

    std::vector<std::string> worst;
    for (size_t i = 0; i < slots.size() && i < 3; ++i)
        worst.push_back(slots[i].text);

    return PBC_Localize("Your weakest gear: {0}.", FactsJoinList(worst));
}

std::string PBC_BuildSharedQuestsStr(Player* bot)
{
    if (!PBC_PTR_VALID(bot)) return "";

    Group* grp = bot->GetGroup();
    if (!grp) return "";

    std::vector<std::string> quests;

    for (uint16 slot = 0; slot < MAX_QUEST_LOG_SIZE && quests.size() < 4; ++slot)
    {
        uint32 questId = bot->GetQuestSlotQuestId(slot);
        if (!questId) continue;

        Quest const* quest = sObjectMgr->GetQuestTemplate(questId);
        if (!quest) continue;

        bool shared = false;
        for (GroupReference* ref = grp->GetFirstMember(); ref && !shared; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member || member == bot || !member->IsInWorld()) continue;

            QuestStatus memberStatus = member->GetQuestStatus(questId);
            shared = memberStatus == QUEST_STATUS_INCOMPLETE || memberStatus == QUEST_STATUS_COMPLETE;
        }
        if (!shared) continue;

        std::string title = PBC_StripWowTextCodes(PBC_GetQuestTitle(questId));
        if (title.empty()) continue;

        if (bot->GetQuestStatus(questId) == QUEST_STATUS_COMPLETE)
        {
            quests.push_back(PBC_Localize("{0} (done, ready to hand in)", title));
            continue;
        }

        std::vector<std::string> progress;
        for (uint8 i = 0; i < QUEST_OBJECTIVES_COUNT; ++i)
        {
            int32 target = quest->RequiredNpcOrGo[i];
            uint32 need = quest->RequiredNpcOrGoCount[i];
            if (!target || !need) continue;

            std::string name = PBC_StripWowTextCodes(quest->ObjectiveText[i]);
            if (name.empty())
                name = target > 0 ? PBC_GetCreatureName(static_cast<uint32_t>(target))
                                  : PBC_GetGameObjectName(static_cast<uint32_t>(-target));
            if (name.empty()) continue;

            uint32 have = std::min<uint32>(bot->GetQuestSlotCounter(slot, i), need);
            progress.push_back(name + " " + std::to_string(have) + "/" + std::to_string(need));
        }
        for (uint8 i = 0; i < QUEST_ITEM_OBJECTIVES_COUNT; ++i)
        {
            uint32 itemId = quest->RequiredItemId[i];
            uint32 need = quest->RequiredItemCount[i];
            if (!itemId || !need) continue;

            std::string name = PBC_GetItemName(itemId);
            if (name.empty()) continue;

            uint32 have = std::min<uint32>(bot->GetItemCount(itemId), need);
            progress.push_back(name + " " + std::to_string(have) + "/" + std::to_string(need));
        }

        if (progress.empty())
            quests.push_back(title);
        else
            quests.push_back(PBC_Localize("{0} ({1})", title, FactsJoinList(progress)));
    }

    if (quests.empty()) return "";

    std::string list;
    for (size_t i = 0; i < quests.size(); ++i)
    {
        if (i > 0) list += "; ";
        list += quests[i];
    }
    return PBC_Localize("Quests you share with your party: {0}.", list);
}

std::string PBC_BuildLootFactStr(Player* bot, ItemTemplate const* tmpl)
{
    if (!PBC_PTR_VALID(bot) || !tmpl) return "";
    if (bot->CanUseItem(tmpl) != EQUIP_ERR_OK) return "";

    uint8 slot = bot->FindEquipSlot(tmpl, NULL_SLOT, true);
    if (slot == NULL_SLOT) return "";

    Item* current = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
    ItemTemplate const* currentTmpl = current ? current->GetTemplate() : nullptr;
    if (!currentTmpl)
        return PBC_Localize("This item is yours now. You can wear it, and your {0} slot was empty.", GearSlotName(slot));

    if (currentTmpl->ItemId == tmpl->ItemId || currentTmpl->ItemLevel >= tmpl->ItemLevel)
        return "";

    return PBC_Localize("This item is yours now. You can wear it, and it is better than your {0} (item level {1} against {2}).",
                        ItemNameOf(currentTmpl), std::to_string(tmpl->ItemLevel), std::to_string(currentTmpl->ItemLevel));
}
