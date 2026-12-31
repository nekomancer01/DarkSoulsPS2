# How the menus work, and how we know

**What this is:** how DSR's Start menu, item options and bonfire menus behave, where each rule comes from, and where
the port differs. The sister of `notes/CAMERA.md` and `notes/MOVEMENT.md`. Facts only (table fields, measurements), no
decompiled code and no game images. Gaps in the port are listed at the end; each should have a row in
`notes/TECH_DEBT.md`.

Evidence labels: **LIVE** measured in DSR, offline, 2026-12-28 to 30. **DATA** read from DSR's params, maps or event scripts.
**DERIVED** a rule fitted to LIVE results. **OPEN** not known yet.

The code: `src/menu.c` (the Start menu: screens and input), `src/menukit.c` (what every screen is made of: lists, tabs,
boxes, held buttons), `src/menuval.c` (the character's numbers), `src/itemuse.c` (which options an item has, its
question, the start of a use), `src/itempage.c` (an item's numbers and their colours), `src/menuhelp.c` (what the
numbers mean), `src/portrait.c` (the character on the status screen), `src/gesture.c` (the gesture bar), `src/pickup.c`
(drops, the item box, the prompt line), `src/drb.c` (layouts, their art, icons), `src/items.c` (a card per item: stats,
name, help line, icon), `src/progress.c` (inventory), `src/restmenu.c` (the bonfire's screens and a blacksmith's), `src/shopmenu.c`
(a shop, Frampt's Feed, Attune Magic), `src/bonfire.c` (resting, kindling), `src/talk.c` (what people say and which menu
that opens), `src/frame.c` (who gets the pad).

## 1. The game keeps running

- With any Start menu screen open (bar, Equipment, its pick list, Inventory, its option list, the drop box, Status,
  System) the left stick still moves the character at full running speed and the right stick still turns the camera.
  LIVE: 3.0-3.6 m in 1 s in every screen, 3.1-3.3 m with no menu.
- The whole sequence open, Equipment, pick list, choose, equip, close works without releasing the stick. LIVE.
- The d-pad moves the cursor; the left stick does not. LIVE.
- No button does anything to the character while a screen is open: R1, L1, R2, L2, Square, Triangle, R3 and L3 tried
  on the bar, Equipment, Inventory and Status. LIVE.
- Opening the menu lets go of what was held: a raised guard drops, a dash (5.2 m/s) falls back to a run (3.9) and
  stamina recovers. LIVE.
- A button still held when the menu closes acts then: L1 guards, R1 attacks at once, Circle with the stick dashes. The
  Circle that closed the menu never rolls or steps back, held 0.03 to 0.30 s, with the stick or without; the same tap
  without a menu does. LIVE.
- The first 10 frames (of 60 a second) after the bar comes up take no press. LIVE.
- The menu can be opened in the middle of an attack. A 9 m fall with damage and three enemy hits left it open; dying
  closes it within 0.5 s. LIVE.
- System's Quit Game is greyed out while in another world. LIVE.
- The Start menu does not pause the world. At a bonfire the character is seated and does not move.

## 2. Which options an item has

The option list always has the same four entries: Use Item, Drop, Change Order, Reset Order. An unavailable entry is
struck through; the cursor can stand on it and choosing it does nothing. LIVE.

The list opens on the entry the cursor last stood on, chosen or not, whatever the item or tab, for as long as the inventory stays open. LIVE.

**Do not keep a list of items.** Every answer comes from the item's row in `EquipParamGoods` plus the player's state.

### Drop

| Kind | Rule |
|---|---|
| Goods (all kinds) | `isDrop` = 1, and not in a quick slot (LIVE, 3 items) |
| Weapons, ammunition, armour, rings | always, unless equipped |

While an item's motion plays, and in the air, Use Item and Drop are struck out for every item. LIVE.

### Use

Only goods can be used. All of these must hold:

| # | Condition | Fields | Evidence |
|---|---|---|---|
| 1 | The item does something | `goodsUseAnim` is not 254, and one of: `refId` is not 0 or -1, `goodsUseAnim` is not 0, `opmeMenuType` is not 0 | DERIVED; matches every item tested. No key item, material or spell passes it |
| 2 | Not an online item while offline | `disable_offline` = 0 | LIVE, 12 items |
| 3 | The player's state allows it | `enable_live` (human), `enable_gray` (hollow), `enable_white` (white phantom), `enable_black` (dark phantom / invader) | `enable_gray` and `enable_black` LIVE; the other two DATA |
| 4 | A weapon in the right hand, if it needs one | `isDisableHand` = 0, or the right hand is not bare | LIVE: resins, Repair Powder |
| 5 | Its place, if it has one | section 3 | LIVE |
| 6 | Its covenant, if it has one | `vowType0`-`15` | DATA. Only four items, all online: Red Eye Orb, Eye of Death, Blue Eye Orb, Dragon Eye |
| 7 | Another world to leave (Black Separation Crystal) | `opmeMenuType` = 4 | struck out in the player's own world, available as an invader, and using it returns home: LIVE. With a summoned NPC phantom: OPEN |
| 8 | No effect of its group is running | `useLimitCategory` = N, and no SpEffect with `spCategory` 9999 + N is on: 1 the resins, 2 Green Blossom, Elizabeth's Mushroom and Transient Curse, 3 the dragon stones | LIVE: struck out, refused from the quick slot too (7510). A resin runs 60.5 s and ends when the right hand's weapon is changed |

Without rules 5, 7 and 8 this matched 47 of 49 consumables; the other two were the Black Eye Orb and the Black Separation
Crystal, which are what rules 5 and 7 are for.

Other fields used by the menus: `goodsType` (tab), `sortId` (default order; matched on all 13 items checked), `isEquip`
(can go in a quick slot), `isDeposit` (can go in the Bottomless Box), `maxNum`, `isConsume`, `isOnlyOne`,
`yesNoDialogMessageId` (the question asked before use).

## 3. Items tied to a place

A map file can hold an NPC-invasion record (MSB event type 12). It names the item that starts it, the flag it sets and
the region where it works. DATA. The whole game has two:

| Item | Map | Region | Flag |
|---|---|---|---|
| 115 Black Eye Orb (Lautrec) | m15_01 Anor Londo | 1512100, sphere, 31 m, centre (485.0, 139.8, 255.0) | 11510700 |
| 116 Black Eye Orb (Shiva) | m11_00 Painted World | 1102800, sphere, 5 m, centre (-22.75, 55.5, 893.3) | 11100700 |

- Item 115: Use Item struck out at Firelink, and in Anor Londo 35.7 m from the centre; available at 28.0 and 27.2 m. LIVE.
- Using it offline asks "Try invading world of the Fire Keeper's killer?", shows "Searching for world of the guilty",
  loads, then "Invaded the world of Knight Lautrec the guilty". LIVE.
- As an invader, items with `enable_black` = 0 are struck out (Humanity, Twin Humanities, Elizabeth's Mushroom, the
  orb itself); the Silver Pendant and the Black Separation Crystal are available. LIVE.
- Whether item 116 can be obtained in a normal game: OPEN.

## 4. Using, dropping, ordering (LIVE unless marked)

**Use**

- It closes the whole menu and plays the item's own motion, as from the quick slot, also while running.
- Chosen while the character is busy, it waits for them to be free, but only about 0.6 s (35 frames of 60 yes, 38 no). Then
  nothing happens and nothing is used up. The quick slot waits as long, a question before use too.
- In the air Use Item and Drop are struck out, and are back on landing with the list still open.
- From a quick slot the item is the one shown when Square was pressed. Down turns the slot during the motion, but what is
  played and used up stays the first.
- When the last one of an item is used up while the inventory is open, the whole menu closes, wherever the cursor is. The bar,
  Equipment, Status and System stay open.
- Items that can be eaten several at a time first ask "Use item. Specify quantity.", starting on OK, even with one held:
  `goodsUseAnim` 9, `goodsType` 0 and no question (the soul items 400-409, Humanity 500, Twin Humanities 501). Three
  Humanity take one motion and give three.
- Items with a question (`yesNoDialogMessageId`) show it as YES / NO at the bottom of the screen, starting on YES from the
  menu and from a quick slot. The character still moves and the camera turns; no other button does anything, Start
  included. After it closes, another question opens only 0.7 to 0.8 s later.
- An item that cannot be used, used from a quick slot, plays 7510 (a shake of the head) and stays.

**Drop**

- Things that stack ask "Drop item. Specify quantity.", from 01; weapons, armour and rings "Drop item". OK / CANCEL,
  starting on CANCEL.
- In a quantity box up adds one, down takes one, past the ends it wraps; held it repeats as a list does.
- The inventory stays open on the same row. About 0.5 s after OK the item lies where the character is by then.
- What lies there shows its kind (effect files, DATA): a sword and shield for weapons and ammunition (99042), armour
  (99041), a ring (99040), a bag for goods (99044). It turns once in 3 s and rises and sinks 0.1 m, in a faint orange
  glow with sparks.
- Durability is kept. Drops share DSR's list of 30 with what enemies leave, the oldest going first. They survive a bonfire
  rest and are gone after every loading screen: a death, a warp to another area, quitting.

**Order**

- Every item carries an order number: `sortId` x 4096 plus the index of its record, so a list is in `sortId`
  order and equal ones follow the free records. Change Order moves one number to its new place and shifts those between;
  the order stays after closing the menu. Reset Order puts every tab back, but not what
  is stored in the Bottomless Box: that keeps the number it had when the first one was stored, and gets it back when taken
  out with none held.
- Change Order: pick an item, then its place; the rows other than the two are darkened, the tabs are out of reach. Then
  another can be picked. Circle goes one step back.
- Reset Order asks "Reset item order?", OK / CANCEL, starting on CANCEL.

**Picking up**

- Reach is 1.40 to 1.425 m, whichever way the character faces.
- With several things in reach the prompt line shows one, by its kind and not by its distance: the bloodstain ("Recover lost
  power"), an object to use ("Open", "Pull lever"), a treasure ("Pillage corpse", "Pillage treasure chest"), "Rest at
  bonfire", a drop ("Pick up item"). "Toggle" (Triangle) under it
  goes on to the next kind and round. Several drops are one entry; the oldest is taken first, also when a newer one lies nearer. Out of reach and back, the
  first is shown again. (Measured: each of these before a drop, the bloodstain before a corpse. The rest is ASSUMED.)
- Nothing is offered, and Cross does nothing, while the character does anything but stand or walk: an attack, a backstep, an
  item, the shield up. The prompt is back as they return to standing. (Measured with a drop; ASSUMED for the other kinds.)
- During the pickup motion (7520) the next prompt, or the box's OK, comes after 0.6 s and works from then on.
- The bloodstain is reached from about 1.2 m, whichever way the character faces; running over it does nothing. Cross plays no
  motion: souls and humanity are back at once, the stain goes, its green glow fades over 1.4 s, and RETRIEVAL comes up on
  the band of BONFIRE LIT: from 0.33 s, in over 0.8 s, there for 1.1 s, out over 0.5 s.
- The item box stays until its OK (Cross), through walking, rolling and the Start menu. The next pickup comes in at the
  bottom, the others move up; the same item again is a row of its own.
- **Objects** (`ObjActParam`): the prompt shows within twice `validDist` of the object's reference point, on its side within
  `validObjAngle`, facing it within `validPlayerAngle`, all three measured in space, so height counts. The point is the
  model's dummy poly 100 for a chest and a door, 101 for a door's other side, and the origin for a lever. Pressing Cross
  puts the character onto the object's marker in the first frame (120 / 121 for a door, 191 for a lever, a chest none) and
  starts the motion: 7521 a chest, 7112 / 7110 a door from the front / behind, 8000 a lever.
- A chest takes two presses: "Open", and when the motion ends "Pillage treasure chest", within 1.42 m from every side; that
  one plays 7522.
- An open door shows "Close" from its dummy polys 110 (front) and 111 (behind), within 1.0 m, 50 degrees to the side and 50
  degrees of facing (LIVE, two doors; ASSUMED fixed, not from the row). Where both reach, 111 counts. From 110 the character
  is put onto 130 and plays 7113, from 111 onto 131 and 7111, which walks them through. The object plays its anim 1 and the
  door's flag is cleared.
- A locked door (no key in the bag, `spQualifiedType` 1) also shows "Open", from both sides. Cross plays no motion and brings
  up `actionFailedMsgId` with OK: "It's locked". The sticks work meanwhile, no button but Cross and Circle does anything, and
  both of those close it; the prompt is back 0.85 s later. With the key it opens, "Used Basement Key" stands there without OK
  for about 2 s (EMEVD 2007[01]), and the key stays in the bag.
- `spQualifiedType` 2 wants a SpEffect on the player: 4150, which the map keeps on them on one side of the door. From the
  other: "Does not open from this side".
- A door that was locked cannot be closed again: its event switches all four places off (2005[14]: 0 / 1 open from the front /
  behind, 2 / 3 close). DATA + LIVE, both kinds.
- With the box up its OK is one more entry for Triangle, after the actions.

## 5. What the menu remembers (all LIVE)

| Action | What is kept |
|---|---|
| Changing tab inside the inventory | Each tab keeps its scroll position. The cursor keeps its place on the screen; a tab with fewer rows moves it up, and it stays there |
| Circle back to the bar | The bar stays on that screen's icon; the screen itself is reset |
| L1 / R1 to another screen and back | The screen is reset (checked on Equipment) |
| Closing the menu (Start) | Nothing |
| Using an item, which closes the menu | Nothing |
| Dropping an item | The inventory stays open at the same row; if the item is gone, the next one moves up into it |

Reset means: the bar on Inventory, the inventory on its first tab and first item, Equipment on the first right hand slot.
So the first rows shown after opening the menu are always the same ones.

## 6. Moving the cursor (all LIVE)

| Button | Bar | Inventory | Equipment | Status, System |
|---|---|---|---|---|
| D-pad left / right | next icon | next tab | next slot | - |
| D-pad up / down | - | next row | next row of slots | next entry |
| L1 / R1 | next icon | next screen | next screen | next screen |
| L2 / R2 | - | four rows | four rows in the pick list | - |
| Triangle | - | next status page (of 3) | next status page | Status: the second page |
| Square | - | detail page | unequip | - |

- The four screens go round: Inventory, Equipment, Status, System, Inventory. Each opens reset (section 5).
- A press at the end wraps to the other end: bar, tabs, lists, slots across and up / down. A held button stops there.
- The d-pad repeats when held: first after 0.32 s (19 frames of 60), then every 1/6 s, from 2.0 s after the press 30 a
  second, with no steps between. A new direction starts afresh. L2 and R2: after 0.15 s, then every 1/6 s for as long as
  they are held. L1 / R1 do not repeat.
- With one direction held, another pressed acts at once and then follows the running beat. Up wins over Down.
- L2 / R2 move the window and the cursor four rows, each as far as it goes: near an end the cursor goes on to the last or
  first row. They never wrap.
- OK / CANCEL and YES / NO turn once per press of Left or Right, held or not, and wrap. Up and Down do nothing there.
- The slots of the three Equipment rows do not line up. Up / down goes to the slot nearest across; between two equally
  near ones, the right one (the third quick item slot goes down to the first bolt slot).

## 7. Equipment (all LIVE)

**The grid and the pick list**

- The pick list shows every inventory entry that fits the slot and opens on the equipped one. There is no "Remove" row.
- Equipped items carry a red seal in lists, also those in another slot. Choosing one of those moves it; choosing what the
  slot already holds does nothing.
- Square on the grid unequips. An empty hand reads "Fists", an empty armour slot "Head", "Body", "Arms" or "Legs".
- The Ring of Favor and Protection (`isEquipOutBrake`, the only one) asks "This ring breaks when removed. OK to unequip
  this ring?", starting on CANCEL, when it is taken off or another ring takes its slot. Moving it to the other ring slot
  asks nothing.

**The pages (Square, "Toggle Display")**

- Weapons, armour and ammunition: rows, then numbers, then the long description, then rows again. Everything else: rows,
  then one page. Rings, goods and key items show the description there, spells numbers and description together.
- The page stays while the cursor moves and, in the inventory, from tab to tab. Going back to the grid, to another screen
  or into Change Order returns to the rows. The inventory's option list opens over a page and closes back to it.
- The pick list compares with what the slot holds: better in blue (0, 75, 255), worse in red (180, 0, 0), equal in white,
  an unmet requirement in red. An empty hand counts as Fists, bare skin as nothing. An empty ammunition slot compares
  nothing, and the inventory never does.
- The character columns beside the pick list already count the item under the cursor, in the same colours. With an item
  another slot holds, that slot counts as empty.

**The numbers**

- Attack: left the weapon's own (base x reinforcement), right what the rest changes: stat scaling, unmet requirements, low
  durability and, for bows and crossbows, the ammunition in the *first* slot. Rows of a list show the own attack only.
- While the player holds a weapon in both hands every weapon is shown with strength x 1.5; bows always are, and their
  strength requirement is shown x 0.666, rounded up.
- "R Weapon 1" and its kind are the four elements added up, 20 for Fists.
- Bonus letters by the scaling x reinforcement: over 140 S, 100 A, 80 B, 50 C, 20 D, 0 E.
- Bows show "ShotRange", catalysts, talismans and flames "MagAdjust" as the first attack row.
- Durability weakens an item once it is at 30 % (x 0.7) and at 0 (x 0.5): attack, defence, poise and resistances. On a page
  the worn item's damage reduction, poise and resistances are weakened by the durability of the item it is compared *with*.
- Rings: HP, stamina and equip load rates are cut to whole points, HP from a ring comes empty, stoneplate rings add to the
  defences, the bite rings multiply only the resistance that comes from the stats, not the armour's. Attack rings and the
  tearstone rings change nothing in the columns.

## 8. Bonfire (all LIVE)

**The list**

- Order: Leave, Level Up, Reinforce Weapon, Reinforce Armor, Repair Equipment, Attune Magic, Access Bottomless Box,
  Warp, Covenant, Kindle, Reverse Hollowing. An entry whose key item is missing (smithboxes, Repairbox, Bottomless Box,
  Lordvessel) is not there; Attune Magic comes with event flag 719, Covenant once any covenant was joined.
- It is up within 0.1 s of the press, while the character is still standing, and takes input while they sit down.
- HP is full 0.75 s after the press; the enemies are back in their places after 2.08 s.
- It opens on Leave, and is back on Leave after every submenu and message. Up from the top wraps. Circle closes it at once
  and the character stands up (about 2 s).

**An enemy near**

- The map names, for each piece of floor, the bonfire it belongs to (MSB `DisableBonfireEntityID`, DATA; six pieces at
  Firelink's). While a hostile stands on one of them the fire is out: no prompt, and the button does nothing. Distance
  plays no part. A killed one counts for another 2 s, while it falls.
- One that gets there during a rest ends it, whatever screen is up: the list closes within 0.1 s, what was raised in Level Up
  but not accepted is lost, no souls are spent, and the character stands up as after Circle. Hits then land as on anyone
  standing.
- In the first 2.08 s the same: the list closes, but the character sits down to the end before getting up, HP is still
  refilled and the enemies are still put back. A hit in that time does its full damage and does not interrupt the motion;
  one before the refill at 0.75 s is made good by it.

**Kindle, Reverse Hollowing**

- The list goes away for a one-line box: a question starting on NO, or a reason with OK alone ("No humanity", "Cannot
  kindle while Hollowed"). NO, Circle or OK bring the list back, 0.43 s after the
  press (measured with OK). An answered box fades out in about 0.25 s.
- YES plays a motion 0.4 s after the press: up, kneel, sit again (7699 for Kindle, 7697 for Reverse Hollowing). Kindle takes
  its humanity at 4.1 s and the list is back at 7.1 s; Reverse Hollowing at 3.9 s and 6.8 s. The character is human then, and
  HUMANITY RESTORED comes up right after: in over 0.8 s, there for 0.5 s, out over 0.8 s.
- Kindling takes the last humanity too.
- (Lighting a bonfire: BONFIRE LIT starts 2.0 s after the press, in over 0.8 s, there for 1.5 s, out over 0.5 s.)

**Level Up**

- Eight stats and ACCEPT, starting on Vitality. Right raises, Left lowers again, never below what the character has. The
  arrows are on the cursor's row only, each only if it would do something.
- What would change is blue, and a price that cannot be paid red. Square goes through the character's values and a page
  for each of the four weapon slots.
- Cross asks "Confirm reinforcement", Triangle "Reset reinforcement. Is this OK?", Circle "This will cancel reinforcement.
  Is this OK?", all starting on CANCEL and only if something was raised. Without that Circle leaves and the others do
  nothing. After OK the screen stays.
- The price (DERIVED, exact at levels 7, 8, 9, 10, 26 and 81): with x = level + 81, (0.1 + 0.02 max(x - 92, 0)) x² + 1.5,
  cut to whole souls. 775 at level 7, 829 at 10, 4,581 at 26, 39,367 at 81.

**Reinforce Weapon, Reinforce Armor**

- Only what can still be reinforced here, each row before and after, with the souls and material held and needed below the
  list. A row that cannot be paid is dimmed but can be chosen: "Insufficient souls", or if those suffice "Insufficient
  materials". Values in the rows are cut to whole numbers.
- Square shows the full sheet before and after, better in blue, titled as what the item becomes.
- "Reinforce X into X+1?" starts on CANCEL. Afterwards "X reinforced into X+1.", the item keeps its place in the lists and
  its durability is full. An item that is finished leaves the list and the next one takes its row.
- With nothing to show: "No weapons for reinforcement", "No armor for reinforcing", and OK. When the last one is
  finished on the screen itself, it stays open and empty.

**Repair**

- Only damaged items, weapons and armour in a tab each. The price is the item's full repair price times the durability it
  has lost, rounded up. One that cannot be paid is red, not dimmed.
- "Repair for N souls?" starts on CANCEL. With nothing damaged: "No equipment requires repair". With only
  armour damaged it opens on the armour. After the last repair the tab stays open and empty. Crystal weapons (DATA,
  `disableRepair`) are listed and answer "Cannot repair crystal weapon".

**Bottomless Box**

- One list of what is held and what is stored, in the inventory's eight tabs, order and pages, with a Held and a Storage
  count beside each row. The key item and spell tabs are empty: goods whose `isDeposit` is 0 are not listed (DATA).
  The icons have no count of their own; what is worn or in a quick slot has its red seal.
- L1 takes one out and R1 puts one in, held they repeat like the d-pad. L3 takes out all, R3 puts in all, or as many as
  fit. The row stays where it is, at 0 on one side.
- Held and stored each go up to the item's stack (99 for most goods, 999 for ammunition, 1 for one-of-a-kind goods). Each
  weapon, armour piece and ring is a row of its own and keeps its durability, level and place. Over the limit nothing
  happens.
- What is worn stays: a stack of equipped arrows or a quick-slotted good goes in down to its last one, a worn piece not
  at all. No message.
- Cross moves the cursor onto the counts: Left takes one out, Right puts one in, Up and Down go through the rows, L1, R1,
  L2, R2, L3, R3 and Square do what they do in the list, Cross nothing. Circle goes back to the list, and from there closes
  the box.

**A stack that is full**

- What fits is taken and named in the item box (no box if nothing fits). The rest lies on the ground: from a treasure or an
  award at the player's feet, as something they dropped, right after the motion; from a drop where it was. The treasure
  counts as taken. Nothing goes to the Bottomless Box by itself.

**Warp**

- Resting at a bonfire makes it one to warp to, if it is one of the exe's 21 (each with an event flag, 200 to 220). They
  are listed in the exe's order, without the one the player sits at. None: "No bonfires available for warping" and OK.
- Eleven rows show. Up and Down go round the ends, L2 and R2 move a single row and stop there.
- The Painted World's bonfire is listed elsewhere, but at it Warp answers "This bonfire is cut off from the others. Cannot
  warp." and OK (event flag 706, which the Lordvessel sets and that map clears).
- "Warp to selected bonfire" starts on OK after a loading screen, and on CANCEL once a Drop box has been opened since, even if
  cancelled. OK closes both at once, the box fading over 0.25 s; the character turns to
  the fire, stands up and raises an arm (motion 7725). From 2.5 s smoke covers the screen while the character fades out,
  and at 4.0 s the loading screen comes.
- At the other bonfire's spawn point the character gets up from one knee (motion 6950) as the picture comes back; the stick
  cuts that short from 1.5 s on. A death ends the same way.
- HP stays as it was, and so does the respawn point: a death after a warp goes back to the last bonfire rested at.

**The smoke** (effect 90010) covers the whole screen at every rest too, from 0.7 s after the press for 3 s, under the list.
One texture on three layers that drift down at different speeds.

**Attune Magic**

- The slots in a row on top, below them the spells held, on the right the character's values (Triangle goes through three
  columns). The cursor starts on the first slot and goes round the ends.
- Cross on a slot moves into the list, Cross on a spell attunes it and is back at the slot. Square takes a slot's spell out;
  in the list it shows the description. Circle in the list goes back to the slots.
- The attuned spells have no gaps: one goes to the first free slot, wherever the cursor is, and when one is taken out the
  ones after it move up.
- A spell that is attuned as often as it is held is greyed, and so is one that does not fit into the slot under the cursor
  next to the others. Cross does nothing on either and says nothing. Total Uses is 0 on one that does not fit.
- Fewer slots than spells attuned (the attribute lowered; a ring taken off, ASSUMED): they all stay and show, every spell is
  greyed, the cursor only reaches the slots there are; taking one out brings the next one there.
- The third column shows the attuned spells in the rings, with their uses left and in all below ("21/21").
- One the character lacks the stats for is attuned all the same, then "Insufficient stats to use this magic".
- "Total Uses" is empty on an empty slot, and in the list tells of the spell under the cursor.
- With no spell: "No magic to attune".

**Covenant**

- The covenants joined so far. The current one answers "Already belong to this Covenant" with OK, then the list again;
  another asks "Join Covenant? (abandons former Covenant)" with OK and CANCEL. It started on OK after a load and on CANCEL once
  a covenant was joined, as Warp's question.
- OK closes everything; a light plays around the seated character from 0.5 to 3 s, and at 4 s comes "Covenant established" with
  OK, then the list.

## 9. Explanations and the second status page (all LIVE)

**Explanations (Select)**

- They open on the status screen (33 rows on the first page, 10 on the second), on an item's page of numbers (weapons,
  bows, catalysts, armour, spells and ammunition in the inventory; the same but spells in the pick list) and on Level Up's
  pages. Not on the bar, rows of a list, a page of text, rings, goods, the equipment grid, System, Repair or the
  bonfire's list and box. On Reinforce's sheets too, though their key guide does not say so.
- They open and close at once. Everything, the world too, goes to 0.215 of its brightness except the row under the cursor,
  which gets a frame and a brown tint. Its text stands right below, one or two lines: from the row's left edge, centred on
  it or up to its right edge, by the third of the screen the row's middle is in.
- They start on the first row each time. Down and Up go through the columns one after the other, and round the ends. Left
  and Right go to the row nearest in height in the next column (of two as near, the upper one), and round. Held, they
  repeat like a list's and stop at the end of the column.
- An attack's type (slash, thrust ...) is a cell of its own beside the first row: Right from that row, Down from it to the
  row below. Down and Up pass it by, except on the ammunition page. In the pick list name and type are one cell, the first.
- Circle goes back to the page. Start closes the whole menu. Nothing else does anything, Select too.

**The second status page (Triangle, "Toggle Display")**

- Name, sex, class, gift, physique, face, hair and its colour, then level, stats and humanity; the equipment as small
  icons, without the attunement slots; and the character with what is worn and held, facing the viewer in a light of its
  own. They breathe in the stance the right weapon has in one hand (a Zweihander on the shoulder), also while two-handing;
  the shield is on the back then. Triangle goes back, and the first page is up again the next time.

## 10. Gestures (all LIVE)

**The bar (Select in the world)**

- Seven gestures side by side. It is there at once, its texts fade in over 0.25 s. The cursor starts on the fourth.
- The character can go on walking and turning, the buttons do nothing for them. The d-pad's Left and Right go round the
  ends. Circle and Start close it, Start without opening its own menu.
- Cross closes the bar and plays the gesture, out of a walk too. It blends in and out over 0.3 s. Attack, roll and guard
  do not cut it short; the stick does near its end (Praise the Sun: 3.47 s, where its motion's own cancel window opens).
- The bar can be opened again while a gesture plays.

**The list (Triangle, "Select gesture to assign")**

- The gestures known, in the order of the table, four rows at a time, a red seal on those on the bar. It opens on the
  first row, at once. Up and Down go round the ends, L2 and R2 move one row and stop there.
- Cross puts the gesture on the bar's slot and closes the list; one that is on the bar already changes places with it.
  Circle goes back to the bar, Start closes both.

| | Gesture | Good | Motion | | Gesture | Good | Motion |
|---|---|---|---|---|---|---|---|
| 1 | Point forward | 9001 | 6805 | 9 | Joy | 9004 | 6825 |
| 2 | Point up | 9008 | 6802 | 10 | Shrug | 9005 | 6830 |
| 3 | Point down | 9009 | 6803 | 11 | Look skyward | 9010 | 6804 |
| 4 | Beckon | 9000 | 6800 | 12 | Well! What is it! | 9011 | 6806 |
| 5 | Wave | 9006 | 6815 | 13 | Prostration | 9012 | 6807 |
| 6 | Bow | 9003 | 6810 | 14 | Prayer | 9014 | 6809 |
| 7 | Proper bow | 9013 | 6808 | 15 | Praise the Sun | 9007 | 6801 |
| 8 | Hurrah! | 9002 | 6820 | | | | |

A good's number less 9000 plus 22 is the request the player's state machine takes (states 257 to 271, DATA).

## 11. How the port does it

DSR keeps every menu texture, icon and text in memory. The PS2 cannot, and does not need to: what a menu shows next is
nearly always one of a few things, because it always opens at the same place (section 5) and moves a row or a tab at a
time.

- **Cards.** Everything a row shows of an item (stats, name, help line, 32 x 32 icon in 16 colours) is one 704 B record
  on the disc (`cards.bin`). 64 are in memory (44 KB): what is worn always, then what is on the screen, then what the
  next presses can reach. Rows next to each other in a list are next to each other on the disc.
- **Long descriptions** (`desc.bin`, 424 KB) stay on the disc, 2 KB at a time. The one under the cursor is read once the
  cursor rests, so it is usually there before Square asks for it. Four such pieces are kept.
- **Layouts and art.** The bar's file stays in memory (36 KB), so the bar shows in the frame Start is pressed. Behind it
  the four screens' layouts and their one shared texture are read; going between screens then loads nothing. Choosing a
  screen 4 frames after Start waits 11 frames, from about half a second on none.
- **Video memory** is borrowed from the map: 40 KB for the bar, 312 KB once a full screen has been open.
- **Gestures.** The bar's file (72 KB) and the seven pictures on it stay in memory too, so it shows in the frame of the
  press. The 15 motions stay on the disc (half a megabyte) and one is read as soon as the cursor is on it, into the memory the
  weapons' motions share.
- **The character on the status screen** is drawn by the same programs as in the world, over the finished menu, into the
  plate's part of the picture with that part's depth cleared.
- **The bonfire's screens** come in the same way, with a shared texture of their own. The list's file is read when the
  prompt shows, so the list is there in the frame of the press.
- **Dialogs in dialogs.** `menu.drb` stretches every sub-dialog from its own size to the box it is placed in. Most have
  the size of their box, so it is easy to miss: Level Up's columns only meet in one line with it (LIVE).

Measured in PCSX2, 2026-12-28, running about 25 m through the start of the Undead Burg with its hollows awake:

| | Frame rate | Map batches not drawn | Map read from the disc |
|---|---|---|---|
| No menu | 29.7 | 0 | 4.6 MB |
| Bar open | 29.6 | 0 | - |
| Equipment open | 29.5 | 0 | 4.5 MB |
| Every weapon in the inventory, the list held at full speed | 29.8 | 0 | 4.2 MB, 18 icons late |

With a full screen open some map textures are drawn a level softer; the screen covers nearly all of them.

## 12. Where the port differs

| DSR | Port | Debt |
|---|---|---|
| An item's use does something | Only Humanity, soul items and Estus have their effect; the others play their motion and are used up | inv-3 |
| Rule 8 of section 2 (one resin at a time ...) | Comes with those items' effects | inv-3 |
| Rule 7 of section 2 (Black Separation Crystal in another world) | Never usable: there are no other worlds yet | menu-10 |
| At 4:3 the menus cover the top three quarters of the screen | Stretched over the whole height, for legible text | menu-3 |
| The second status page shows the looks chosen for the character | Always the Warrior's of the prototype, no name | menu-5 |
| Rings change attack, stealth, regeneration, item discovery ... | Only what section 7 lists | items-2 |
| A warp can go to any of the 21 bonfires | Those whose map is in the build | menu-11 |
| An area's name shows on entering it, after a warp too | Missing | hud-9 |
| A choice made while still sitting down | Waits until the character sits (DSR not measured) | menu-11 |
| System's Options | Does nothing | menu-8 |
| Attuned spells can be cast, a covenant has its effects | They are remembered, nothing more | menu-11 |
| People have voices, move and turn to the player | Lines without sound, the person stands still | talk-1 |
| The item box stays while a menu or a question shows | It comes back when that closes | talk-1 |
| A fire keeper makes the Estus Flask stronger | She says so, and the soul is kept | talk-2 |

## 13. People (all LIVE unless marked)

**What they are.** Each has a talk script (an EzState, `script/talk`, DATA) that asks how far the player is and which flags
are set, says lines, opens menus and hears what was chosen. The rules below are the menus'; who offers what is in the
scripts. `tools/export_talk.py` lists the commands the port knows.

**Talking**

- "Talk" shows while someone would answer. The distance is on the plan, to their middle: Frampt, whose script asks for 3.5 m,
  answers from 3.4 and not from 3.7. It comes before "Pick up item" and before an item box's OK; Triangle toggles. It is
  gone while attacking, stepping back, using an item or with the shield up.
- A line stands at 0.925 of the screen's height, centred, for as long as its voice lasts. Cross goes to the next. The
  character can walk meanwhile; walking off ends it. The item box, a line and a question can show together.
- The list of choices is the bonfire's (F04), on its first row, and is back on it after every screen. Leave and Circle do
  the same.
- Questions are one line on NO ("What is your decision?"), messages one line with OK.

**A shop**

- Eight tabs as in the inventory. Those with nothing in them are dark and passed over, and it opens on the first that has
  something. Changing the tab keeps the cursor's row.
- The wares are in the order of their `ShopLineupParam` rows, except that the first of eight or fewer comes last (DERIVED
  from two shops, 7 and 34 rows: what the C library's sort leaves of entries that all compare equal).
- Beside each row what it costs and how many are held; the labels stay on empty rows. What cannot be paid is greyed, its
  price red: "Insufficient souls".
- A weapon, armour piece or ring asks "Purchase for N souls?" on CANCEL. Goods, ammunition and spells ask how many, from 1
  to as many as can be paid, and round; the price follows. One that sells out leaves the list, the next takes its row, and
  an empty shop stays open.
- Square shows the description. Circle closes. What they say after depends on whether something was bought.

**Modify Equipment** (blacksmiths)

- Without an ember: "Special ember required for blacksmiths to ascend weapons"; with none that fits "No weapons for
  ascension".
- A tab for each kind of ascension the smith has the ember for, in the order of their event flags (331 to 346), the last
  one undoes. Empty ones are not passed over. Then as Reinforce: before and after, souls and material, "Ascend X to X+1?" on
  CANCEL.
- The souls are the price of the weapon's next reinforcement. Undoing takes no material. Which weapon becomes which is
  DATA (`EquipParamWeapon` originEquipWep, `EquipMtrlSetParam`).
- Repair at a smith is the bonfire's.

**Feed** (Frampt)

- What he does not take (`sellValue` -1: the Estus Flask, keys, spells ...) is not listed. Empty tabs are neither dark nor
  passed over. Beside each row its value; no count.
- Worn things are greyed with their red seal: "Cannot feed this item". One asks "Feed this item?", goods and ammunition
  "Specify quantity to feed. Souls gained: N", both on CANCEL.

**Covenants**

- Joining: YES, then "Join Covenant? (abandons former Covenant)" on NO, a motion of prayer, "Covenant established" with OK.
- **Gestures**: "Learn gesture" is on the list once the person's event flag is set (Petrus 280, Andre 282) and shows the
  gesture in the item box.

## Not looked at

Online play. Seen in DSR but not in the port: the title screen, the list of saved games, character creation.
