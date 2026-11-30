#ifndef MOD_PBC_FACTS_HELPERS_H
#define MOD_PBC_FACTS_HELPERS_H

#include <cstdint>
#include <string>

class Player;
class Creature;
struct ItemTemplate;

// ---------------------------------------------------------------------------
// Game facts for prompts
//
// Short sentences read from the game, so a character can talk about its real
// gear, the quests it shares with the party and the boss ahead instead of
// making things up.  The builders need a live Player* and run on the main
// thread; the boss state has its own lock because kills are reported from map
// threads.
// ---------------------------------------------------------------------------

// Loads the boss notes file (PBC.BossNotesPath).  One boss per line:
//   map id | creature entry | order | boss name | note
// Lines starting with # and empty lines are skipped.  An empty path clears
// the notes.  Returns the number of notes loaded.
uint32_t PBC_LoadBossNotes(const std::string& path);

// {gear_facts}: the three weakest armor and weapon slots by item level,
// e.g. "Your weakest gear: feet (nothing equipped), hands (Worn Leather
// Gloves, item level 5) and waist (Rough Belt, item level 8)."
std::string PBC_BuildGearFactsStr(Player* bot);

// {shared_quests}: quests in the character's log that another party member
// also has, with objective progress.  Empty when there are none.
std::string PBC_BuildSharedQuestsStr(Player* bot);

// {dungeon_facts}: the dungeon name, and for a dungeon with boss notes the
// boss ahead (or the first one not known dead) with its note.  Empty outside
// a dungeon.
std::string PBC_BuildDungeonFactsStr(Player* bot);

// Fact for a character that just received an item: it can wear it and it has
// a higher item level than what is in that slot.  Empty otherwise.
std::string PBC_BuildLootFactStr(Player* bot, ItemTemplate const* tmpl);

// Remembers that a boss with a note died in its instance.
void PBC_NoteBossKilled(Creature* killed);

// Looks for a living boss with a note within range of the anchor that is not
// yet in combat.  Returns true the first time each boss is seen in an
// instance, with its name in bossName.  Also remembers corpses it finds, so a
// boss killed before a restart is not named as the next one.
bool PBC_FindBossAhead(Player* anchor, float range, std::string& bossName);

#endif // MOD_PBC_FACTS_HELPERS_H
