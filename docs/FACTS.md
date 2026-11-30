# Game facts

A language model that only sees a character card and a chat log fills the gaps with invented quests, items and boss mechanics. Game facts are short sentences the module reads from the game and puts into the prompt, so a character has true things to talk about.

The default prompts don't use them. Add the variables to your custom prompts (see [Prompts](PROMPTS.md)) and tell the model to speak only from them.


## Variables

| Variable | What it holds |
|---|---|
| `{char_spec}` | The character's active CoA specialization. |
| `{char_spec_context}` | The same as a sentence: "Your specialization is Protection." |
| `{gear_facts}` | Its three weakest armor and weapon slots by item level. An empty slot counts as the weakest. |
| `{shared_quests}` | Up to four quests in its log that another party member also has, with objective progress. |
| `{dungeon_facts}` | The dungeon it is in, and the boss ahead with its note (see below). |
| `{event_facts}` | A fact that belongs to the current event and to this character. Only in `Main.user`. |

A custom `CharacterContext` with the facts:

```
You are {char_name}, a {char_gender} {char_race} {char_class}.
{char_spec_context}
{char_role_context}
{scene}
{combat_status}
{char_group}
{gear_facts}
{shared_quests}
{dungeon_facts}
```

`{event_facts}` goes next to the event in a custom `Main.user`:

```
[CURRENT EVENT]
{event}
{event_facts}
```

`{event_facts}` is filled per event and per character. Today the "character received an upgrade" event uses it. An event that looks something up for a character, such as an item or a quest a player asked about, can pass its result the same way: give `PBC_DispatchGroupEvent` a `PBC_BotFacts` map, or set `eventFacts` on the character's snapshot.


## Item and quest questions

On a CoA realm with SquidBots (mod-playerbots) and CoA Live, a player can link an item or a quest and ask about it: "where do I find these", "best place to farm this", "any prereqs for this?". CoA Live picks the one bot that answers and reads the facts from the world database. With `PBC.ItemQuestAnswers = 1`, that bot's reply is written here: the facts reach the prompt as `{event_facts}`, nobody else replies, and the reply chance isn't rolled. The text starts with "Facts from the server database", so a prompt can tell the model what to do with it:

```
If the facts start with "Facts from the server database", answer the question from them in one or two short lines. Name only what they name. If they say nothing is known, say you don't know.
```

With `PBC.ItemQuestAnswers = 0`, or when the module is off, CoA Live says its own plain line.


## Boss notes

The model doesn't know your server's dungeons, so the module never asks it for tactics. You write them. `PBC.BossNotesPath` points to a text file with one boss per line:

```
# map id | creature entry | order | boss name | note
36 | 644 | 1 | Rhahk'Zor | Two guards come with him. Kill the guards first, then him.
36 | 646 | 4 | Mr. Smite | He stuns the whole party twice and changes weapons. Heal up before each stun.
```

- `map id` is the dungeon's map, `creature entry` the boss in `creature_template`.
- `order` sorts the bosses of a dungeon the way a party meets them.
- Lines starting with `#` and empty lines are skipped. `.chars reload` reads the file again.

`{dungeon_facts}` names one boss: the living boss the party last came close to, or else the first one in `order` that is not known dead. A boss counts as dead once a party member or pet kills it, or once the party walks past its corpse. A boss without a line is never named and gets no tactic.

The kill list is kept in memory. After a worldserver restart inside a half-cleared dungeon, the first boss in `order` is named again until the party passes its corpse.


## Moments to speak

Four events give a character a reason to speak about the facts (see [Events](EVENTS.md)): the party enters a dungeon, a boss with a note is ahead, the party wiped, and the character received an upgrade. Each has its own reply chance in the config, and three of them are off by default.

Two settings keep party chat short:

- `PBC.ReplyOnlyToQuestions` lets a message that mentions nobody get a reply only when it reads as a question.
- `PBC.MaxRepliesPerEvent` caps how many characters react to one event.
