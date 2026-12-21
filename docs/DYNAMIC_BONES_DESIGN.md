# Dynamic bones: design and reverse engineering record

Status on 2026-12-13: design only. Nothing here is implemented and nothing was run in game. Every engine statement comes from static reads of the three executables in `PluginTemplate\Game EXEs` (OG 1.10.163 unpacked, NG 1.10.984 unpacked, AE 1.11.x).

Evidence labels used below:

- **Verified** means I disassembled the site myself in this session, or re-ran the script that produced the number.
- **Lane** means one of three delegated static reads reported it with addresses and I did not re-read that site. Treat it as a strong lead.
- **Inferred** and **assumed** are marked where they occur.

Addresses are RVAs (subtract nothing, add the module base at runtime). The analysis helper is `tools/re/relib.py`.

## Goal

A weapon or body mod can use bones the vanilla skeleton does not have, without shipping a replacement `skeleton.hkx`, and without conflicting with other mods that do the same. The author's part should be naming the bones. Ordering, indices, and conflicts between mods are the plugin's job.

## What mods do today (verified by extracting and diffing files)

- Vanilla third person has 95 bones, first person 94 (no `CamTarget`), power armor 110.
- ZeX appends 33 body bones at indices 95 to 127 and keeps every vanilla bone's index, parent and rest pose.
- "Code's skeleton" is a lineage of weapon skeletons shipped inside weapon mods. Ten installed mods carry a copy (PKM, EFT Pack, SCAR 17, BAS-B, M4 Platform, PKP, AK545, both Combined Arms packs, the MW2019 crossbow, BH AK-74). Three versions exist:

  | Version | Added bones | Third person | First person |
  |---|---|---|---|
  | 1 | 29 | 124 | 123 |
  | 2 | 41 | not seen | 135 |
  | 3 | 49 | 144 | 143 |

  Each version keeps the previous version's bones at the same indices and appends more. All of them append after vanilla. Added names are `WeaponBarrel1/2`, `WeaponChargingHandle`, `WeaponTopCover`, `WeaponEjectCover`, `WeaponEjectCoverBottom`, `WeaponGL*` (5), `WeaponMagazineChild6..40`, `WeaponMagazine2`, `WeaponMuzzle`, `WeaponSafety`.
- The lineage also changes vanilla bones: `WeaponIKTargetR` and `WeaponIKTargetRMirror` are reparented from `Weapon` to `WeaponLeft`, and the rest poses of the vanilla weapon bones differ.
- Across vanilla, the lineage and ZeX there are 177 distinct names, with no name used for two different bones.
- Animation files carry no bone names. In 6,000 installed clips the skeleton name is always `Root`, annotation track names are always empty, and the track-to-bone array is empty or identity except in 10 partial clips. A clip's only trace of its authoring skeleton is its track count (PKM clips: 124).
- Weapon meshes already name nodes after bones. `PKM_Receiver.nif` has nodes `WeaponTopCover`, `WeaponEjectCover`, `WeaponEjectCoverBottom`.

So the conflicts today are two. Mods in the weapon lineage fight over which version wins the file. ZeX and the weapon lineage both claim indices 95 and up.

## What the engine does

### 1. Skeleton load (lane A; OG path below, NG and AE have the same shape)

- Graph load `0x161EDE0` (id 1026106) calls project load `0x1702DA0` (id 1081576).
- Project load creates a per-actor `hkbCharacterSetup` (0x68 bytes), then calls the rig load `0x17074B0` (id 1531506) from exactly one call site.
- The rig load reads `rigName`, fetches the file through the hkx resource database, and stores the file's own `hkaSkeleton` at `setup+0x20` with an addRef. No copy. Inferred: every actor on the same rig file shares one `hkaSkeleton` object.
- Exception: if a ragdoll bone with index 1 or higher has `lockTranslation` 0, graph load builds private copies of both skeletons and both mappers. The copy loops use the source sizes, so they copy a grown skeleton correctly.
- Everything sized from the bone count runs after the rig load returns: the character's output buffer (`0x187F97D`, id 1231125, once), two more outputs at graph `+0x390/+0x398`, the mirrored-skeleton pair map (lazy, identity-filled for all bones, then overlaid with the file's pairs), and a per-update temporary output.

### 2. Havok bone to mesh node (verified on OG)

- `BShkbAnimationGraph+0x2A0` is a table of 16-byte entries `{NiAVObject* node, int32 flatIndex}`, one per Havok bone.
- Builder `0x1704610` (id 167753): reads the bone count at `skeleton+0x30`, resizes the table, and for each bone name calls the name search `0x1BA1420` (id 1134415) on the actor's root. A bone with no node gets `{null, -1}`.
- Its only caller is graph SetRoot `0x1621BB0` (id 1432841), gated by a rebuild flag.
- The biped attach function `0x1C4150` requests a rebuild for slots 32 to 39 and 41, which covers weapons.
- Per-frame write `0x1704940` (id 392182): clamps the count to the table length, skips entries with a null node, and writes rotation, translation and scale into the node's local transform.
- Lane B: vanilla `skeleton.nif` has only `WEAPON` and `WeaponLeft` among weapon nodes. `WeaponBolt`, `WeaponMagazine` and the rest resolve to nodes inside the attached weapon NIF. A new bone therefore needs nothing in `skeleton.nif`. Adding a node there would be harmful, because the search stops at the first match.

### 3. Animation tracks to bones (verified on OG)

- Clip generate (vtable slot 23, `0x18AB6F0`) loads the binding from `control+0x38` and reads `binding+0x20` every frame.
- Scatter `0x19AC9F0` (id 1235493): size 0 at `binding+0x28` means identity. Otherwise each track's entry is read from the array. An entry of -1 is skipped. An entry at or above the bone count is skipped by a signed compare. Any other negative value passes that compare and writes out of bounds.
- Helper `0x1889AC0` (id 48157): with a null array it returns `min(tracks, bones) - 1`. With an array it walks down from `map[numTracks-1]`, so a non-empty array must hold at least `numberOfTransformTracks` entries.
- Lane C: bones that no track drives are zero-weighted, then filled from the animation skeleton's reference pose at the root of the graph (identity for additive clips). The reference pose array must cover appended bones.
- Lane C: a non-empty `partitionIndices` (`binding+0x48`) bypasses the map. No vanilla skeleton parsed has partitions.
- Lane C: the binding is the loaded file's own object, stored by LoadClips `0x17079F0` (id 412129) into a per-load entry. Inferred: characters loading the same file share it. The clip generator caches only the pointer, at `clip+0xE8` and `control+0x38`.
- Lane C: the engine never reads `hkaAnnotationTrack.trackName`.

### 4. The bone ceiling (verified statically, second pass 2026-12-13)

`hkbGeneratorOutput` stores each track's byte offset in a 16-bit field of the 16-byte track header (layout function OG `0x188B750`, id 1193535: `66 89 72 04`, `mov word [rdx+4], si`). The same store is at NG `0x137C695` and AE `0x1496A15`. Readers sign-extend it. Example, OG `0x1701770`: `cmp word [rcx+0x142], 0` then `movsx rax, word [rcx+0x144]` then a float read at `[rax+rcx]`, which is track 19's count, offset and data. An offset above 32767 therefore becomes negative and the read lands before the buffer.

How the layout is sized, all read from the binary:

- The header block is `(numTracks + 1) * 16` bytes. `numTracks` is 23, 21, 20, 13, 12, 8 or 7 depending on the capability bits at `character+0xD4` (`0x187F800`).
- Capacities (`0x188B380`): track 2 = N bones, track 3 = 2N, track 4 = N, tracks 13, 15, 17 and 18 = ragdoll bone count, track 5 = float slots, track 6 = attributes. The rest are constants from the table at `0x3831720`.
- Element sizes from that table: 48 bytes for tracks 0 to 4, then 4, 4, 4, 4, 4, 4, 4, 4, 64, 4, 32, 8, 4, 48, 4, 4, 4, 4.
- Each track is rounded up to 16 bytes. Tracks flagged 4 or 8 add one byte per element, rounded up. Track 2 adds `4 * (N + 1)` bytes of weights, rounded up, plus 48 (`0x188D020`, `0x188D040`).
- That is 196 bytes per bone.

Largest bone count for which every track offset stays at or under 32767:

| Rig | Ragdoll bones | 21 tracks | 23 tracks |
|---|---|---|---|
| Third-person human | 18 | 146 to 147 | 146 |
| Power armor | 15 | 149 to 150 | 148 to 149 |
| First person | 0 | 160 to 161 | 160 to 161 |

The ranges cover 0 to 8 float slots and 0 to 32 attributes, which I did not measure. Plan against the lower figure: **146 for the third-person human**.

Cross-check against shipped data: I ran the same formula over all 442 `skeleton.hkx` files in the base game archives and both mod lists. None exceeds 32767. The largest is the 144-bone weapon skeleton with 18 ragdoll bones at 32064, which leaves room for exactly two more bones. Every shipped skeleton is consistent with the limit, and the community's largest one stops just under it.

What is still not proven: no skeleton above the limit exists to observe, so the failure itself (memory corruption past 146) is inferred from the signed read, not seen. At 148 bones the first track to go negative is track 19. At 177 it is track 5.

Consequence: the full set of 177 known bones does not fit a third-person human. The budget above vanilla is 51 bones in third person and about 66 in first person. A 256-bone limit from the partition bit mask is not the one that binds.

## Design

### What a mod author does

1. Name the extra nodes in the weapon or body mesh.
2. List those names in a text file. A parent is optional and defaults to `Weapon`.

   ```
   ; Data/F4SE/Plugins/OpenAnimationReplacer/Bones/MyLMG.txt
   BeltLink01
   BeltLink02 : BeltLink01
   FeedTrayCover
   ```
3. Export animations as usual.

Authors of existing mods do nothing. See "Learning rigs" below.

### How the plugin learns the track order without asking the author

A clip's track order is the bone order of the skeleton it was exported against. The plugin gets that order from one of four sources, in this order:

1. **Names inside the clip.** If the exporter wrote bone names into the annotation track names, the clip describes itself. The engine ignores that field, so this is safe. The Hax exporter can do this, and it makes order irrelevant.
2. **A skeleton shipped with the clip.** An archive that contains animations and a character `skeleton.hkx` tells the plugin those clips use that skeleton. All ten weapon mods above are packaged this way. OAR already reads BA2 archives, so it can read skeleton copies that lost the file conflict.
3. **A rig file placed with the animations.** For loose-file mods, the author drops their export skeleton into the animation folder under a name that does not conflict (`rig.hkx`). It applies to that folder and below.
4. **Track count.** A clip with N tracks and an empty binding matches the known rig with N bones. Today the counts are all distinct (123, 124, 128, 135, 143, 144). When two rigs tie, the plugin logs it and leaves the clip alone.

A rig is just an ordered list of bone names with parents and rest poses. The text file in the author steps defines which bones must exist. It does not need to define order, because one of the four sources above supplies it.

For authors with no export skeleton yet, the toolkit can generate one from the text file: the installed base skeleton plus the listed bones. Exporting against that file makes source 4 work with no further steps.

### Runtime pieces

**A. Rig registry.** Built once before the first graph loads. It holds every known rig (from archives, loose rig files, text files) and one merged table: bone name, parent name, rest pose, declaring mods.

**B. Skeleton extension.** Hook the single rig-load call inside project load. After the original returns, take `character->setup->animationSkeleton` and, if it is a skeleton the registry extends and has not been grown yet, append the bones it lacks.

- Grow `parentIndices`, `bones` and `referencePose` together into plugin-owned arrays, with the capacity word's top bit set so Havok never frees them.
- Leave `referenceFloats` and `floatSlots` alone. The rig load fails if their sizes differ.
- Guard with a mutex and identify "already grown" by bone name, since the resource database can free and reload a skeleton.
- Never exceed the ceiling for that rig. Compute it from the formula above with the rig's real ragdoll bone count, and keep a margin.

| Runtime | Project load | Call site | Bytes at site | Rig load |
|---|---|---|---|---|
| OG | `0x1702DA0` (id 1081576) | `0x1702FF8` | `e8 b3 44 00 00 40 0f b6 ff b9 01 00 00 00 84 c0` | `0x17074B0` (id 1531506) |
| NG | `0x127D740` | `0x127D9DC` | `e8 2f 73 00 00 84 c0 45 0f b6 f6 b9 01 00 00 00` | `0x1284D10` |
| AE | `0x1397AB0` | `0x1397D4C` | `e8 2f 73 00 00 84 c0 45 0f b6 f6 b9 01 00 00 00` | `0x139F080` |

These rows are lane A's. The NG ids it printed came from a table I have not validated, so I left them out. Check the `E8` opcode and the target before patching, per the multi-runtime rule.

**C. Mesh binding.** No code. The engine binds by name and rebuilds on weapon attach.

**D. Track remap.** For each clip whose rig order differs from the live skeleton, build an int16 array with one entry per transform track: the live index of that track's bone name, or -1 if the live skeleton lacks it. Install it at `binding+0x20` before the clip first plays. Clips that already match stay untouched.

- Only ever write -1 or a valid index.
- The array must have `numberOfTransformTracks` entries.
- Skip bindings with partition indices.
- Hook points (lane C): the LoadClips wrapper `0x1703590` (id 1423904) for clips loaded with the graph, and the animation file manager's vtable slot 2 (`0x16A7000`) or a post-activate read of `clip+0xE8` for clips loaded on demand. OAR's own replacement clones get the same treatment at swap time.
- OAR's existing LoadClips hooks are disabled and assume six arguments. The real function takes eight, so they need rewriting before reuse.

| Function | OG | NG | AE |
|---|---|---|---|
| Clip generate (slot 23) | `0x18AB6F0` | `0x1395240` | `0x14AF5C0` |
| Scatter | `0x19AC9F0` | `0x143EF90` | `0x15592B0` |
| LoadClips | `0x17079F0` | `0x12842A0` | `0x139E610` |
| LoadClips wrapper | `0x1703590` | `0x127DF50` | `0x13982C0` |
| Animation file manager slot 2 | `0x16A7000` | `0x124E390` | `0x13686F0` |
| Bone-to-node builder | `0x1704610` | `0x127EE10` | `0x1399180` |
| Per-frame node write | `0x1704940` | `0x127F260` | `0x13995D0` |
| Graph SetRoot | `0x1621BB0` | `0x12072D0` | `0x1321620` |

NG and AE columns are lane results.

### Conflicts between mods

- **Same name declared twice.** It is one bone. The first declaration's parent and rest pose are used, and a mismatch is logged.
- **A bone the installed skeleton already has.** Never modified. This covers the two reparented IK target bones: whichever `skeleton.hkx` wins the file conflict decides their parent, as it does today.
- **Different index for the same name in different rigs.** Solved by the track remap.
- **More bones than fit.** See the next section.

### The budget problem

Third person has room for 51 extra bones. The weapon lineage alone wants 49 and ZeX wants 33. Three ways to deal with it, in order of effort:

1. **Priority and a clear log.** Bones named in text files come first, then bones from rigs in load order. Bones that do not fit are dropped, their tracks map to -1, and the log names them. `WeaponMagazineChild21..40` are the obvious ones to drop first, since few weapons use them.
2. **Only add what is used.** A rig's bone is added only if some installed mesh or text file names it. This needs a cheap index of node names, which does not exist yet.
3. **Shared slots.** A fixed pool of extra slots, assigned to names per actor at weapon attach. This needs a private binding per clip generator (the pointer at `clip+0xE8` is per generator, so it is possible) and a per-graph fix-up of the bone-to-node table. It lifts the limit for everything except bones that must coexist on one actor. It is a second phase and needs more reverse engineering.

First person is less tight: 94 + 49 = 143 against a limit near 160, and ZeX has no first-person skeleton.

## File evidence (2026-12-13)

Checks run on real mod files, scripts in the session scratch folder.

**Track order equals skeleton order (verified).** PKM `wpnreload.hkx` has 124 tracks and the PKM's shipped third-person skeleton has 124 bones. Of 64 tracks whose translation never changes in the clip and whose bone has a non-zero rest translation, 61 match bone i's rest translation within 0.02. Two controls: shifting the order by one gives 4 of 66, shuffling gives 1 of 50.

**The conflict, shown on one clip (verified).** In that reload the tracks past vanilla that move are 98 and 106 to 116. On the PKM's skeleton those are `WeaponTopCover` and `WeaponMagazineChild6..16`, the belt. On ZeX the same indices are `Penis_03`, `Vagina_R_01`, `Vagina_R_02`, `Butt_L_01`, `Butt_R_01`, `Anus_00..04`, `Breast_L_00`, `Breast_L_01`.

**The remap, simulated (verified).** Live skeleton = ZeX with the 29 missing weapon bones appended. Mapping the clip's tracks by name gives identity for tracks 0 to 94 and 128 to 156 for tracks 95 to 123. Every track resolves. That live skeleton has 157 bones, which is over the 146 limit, so this exact combination needs the "only what is used" rule below.

**Mesh hierarchy matches the Havok hierarchy (verified).** `PKM_Receiver.nif` has a root `WEAPON` with identity transform. `WeaponBolt`, `WeaponMagazine`, `WeaponExtra2`, `WeaponExtra3`, `WeaponTrigger`, `WeaponOptics1/2`, `WeaponTopCover` and `WeaponEjectCoverBottom` are its direct children, and `WeaponEjectCover` is a child of `WeaponTopCover`. Those are the same parents the Havok skeleton gives them. Geometry hangs under each bone node. The mesh also has `WeaponExtra4` and `WeaponExtra5` nodes that exist in no skeleton, so nothing can animate them today.

**Which added bones meshes really use (verified, ten weapon archives, 6,976 meshes).** 37 of the lineage's 49 added bones have a node in at least one mesh. `WeaponMagazineChild29..40` are used by none. The most any single mod uses is 25 (M4 Platform and the PKP). The PKM uses 17.

**A shared bone that matters.** `WeaponIKTargetR` moves in the PKM reload (translation range 25 units), and its parent is `WeaponLeft` in the weapon lineage but `Weapon` in vanilla and ZeX. A lineage clip played on a ZeX-based skeleton would place that target wrongly unless the live skeleton uses the lineage's parent.

## Changes to the design that follow from the evidence

- **Add only bones that are used.** A rig bone is appended only if a text file names it or an installed mesh has a node with that name. The plugin can build that name index from the archives it already reads. This is required, not optional: ZeX plus even the first weapon skeleton is 157 bones.
- **Budget with real numbers, third person (limit 146).**

  | Installed | Bones | Fits |
  |---|---|---|
  | All ten weapon mods, used bones only | 95 + 37 = 132 | yes, 14 spare |
  | ZeX + PKM | 128 + 17 = 145 | yes, 1 spare |
  | ZeX + M4 Platform or PKP | 128 + 25 = 153 | no |
  | ZeX + all ten weapon mods | 128 + 37 = 165 | no |

  First person has no ZeX and no ragdoll: 94 + 37 = 131 against 160.
- **Shared-slot phase.** With ZeX installed, 18 slots remain in third person. A weapon that needs more would lose its highest-numbered bones in third person only. Slot sharing between weapons does not fix that case, because one weapon alone can need 25.
- **Shared bones that rigs disagree on.** A rig that changes a vanilla bone's parent wins over rigs that leave it vanilla. This reproduces what players get today when a weapon skeleton wins the file conflict. It applies to `WeaponIKTargetR` and `WeaponIKTargetRMirror`.

## Second pass on the limit (2026-12-13)

- The character constructor sets capabilities to `0x7F` (OG `0x187DBC8`: `mov edx, 0x7f`), which selects 21 tracks.
- With 21 tracks and 18 ragdoll bones, per-track overflow starts at: tracks 19 and 20 at 148 bones, tracks 16 to 18 at 153, tracks 14 and 15 at 156, track 13 at 162, tracks 5 to 12 at 163 to 165.
- Track 20 is read by Bethesda code at OG `0x17241A0`: `movsx r12, word [rcx+0x154]`, `add r12, rcx`, then a 48-byte copy from that address with no count check in view. Track 19 is read at `0x1701778`, also sign-extended, when its count is above zero.
- So between 148 and 152 bones the damage would be wrong reads or writes on those two tracks. From 153 the ragdoll tracks go too. I could not identify what tracks 19 and 20 carry or how often that code runs, so how quickly 148 bones fails in play is unknown. Only a game run with a skeleton over the limit can show it.

## Raising the limit (idea, not verified beyond what is stated)

The limit comes from where tracks sit in the buffer, not from the buffer's size. The buffer is allocated at full size (32-bit arithmetic in `0x188B4A0`). The three per-bone tracks (2, 3, 4) come early, so every small track after them gets a large offset.

**Reorder the layout.** Place the small tracks first and the per-bone tracks last. Then the small tracks keep small offsets and only the per-bone tracks' own start offsets grow. With about 3.9 KB of headers and small tracks (human, 18 ragdoll bones):

- Order small, 2, 3, 4: last offset is about 3904 + 148N, so N up to about 195.
- Order small, 2, 4, 3: last offset is about 3904 + 100N, so N up to about 288, at which point other limits apply first (a 256-bit bone mask, not yet seen enforced).

Why it looks feasible: on OG the offsets are assigned in one function, `0x188B750` (id 1193535), with three callers (`0x188B5A0`, `0x161C7AD`, `0x173F3A0`). A scan of the graph and behavior code found no other function that writes track offset fields itself. Consumers find track data through the header offset, including the sites checked in this document.

What is not established:

- Whether any code assumes tracks are in index order in memory, for example by computing a track's end from the next track's offset, or by copying a byte range that spans several tracks.
- Whether NG and AE also have a single layout site. One 16-bit store was found on each, but inlined copies were not searched for.
- Behaviour in game. This needs a test skeleton above 147 bones.

**Other options considered.**

- Patch readers from sign-extending to zero-extending loads. Each is a one-byte change (`0F BF` to `0F B7`) and would double the limit, but there are hundreds of inlined read sites across three runtimes and a missed one corrupts memory. Not recommended.
- Shrink tracks 3 and 4 to the original bone count. They are 144 of the 196 bytes per bone. Their meaning is unknown, so this is not safe to attempt yet.
- Give each actor only the bones it needs. Does not help the worst case: ZeX plus one 25-bone weapon is 153.

## Exporter status (F4 Toolkit session, 2026-12-13)

- **Bone names in the clip are implemented.** Export setting `writeBoneNames` (default off) fills `hkaAnnotationTrack.trackName` for track i with the name of the bone that track drives, on full and partial clips. Sample files: `tools/re/samples/bone-names/`. I read them back: the full clips carry 95 names in skeleton order, the partial clips carry `Weapon`, `WeaponMagazine`, `WeaponBolt` with table `[28, 33, 29]`. That read used the same library that wrote them, so it is not an independent parser check. Not tested in game.
- **Rules for OAR's reader, from the exporter's real output:**
  - A full clip's track table is written as identity (0 to n-1) by default, not empty. Treat identity the same as empty.
  - A partial clip carries a real table. Keep it unless the clip has names, in which case rebuild it by name.
  - Annotation track count can differ from transform track count in shipped files. Use names only when there is one per transform track.
- **Not yet in the exporter:** building a skeleton from a base plus named bones, the bone declaration file, `rig.hkx` beside the clip. The weapon importer cannot yet create joints for bones the skeleton lacks; it now logs them.
- **Shared data owed by OAR:** one JSON with the known bone and parent lists and the per-rig limits, so the exporter's checks and the plugin read the same file.

## Risks and things not yet proven

- **No runtime test of anything in this document.**
- **Ragdoll mapper.** Assumed from the Havok SDK, not seen in the binary: the ragdoll-to-animation mapper at `setup+0x28` may need the new indices in its unmapped-bones list. ZeX's mapper object is 64 bytes larger than vanilla's, which fits that.
- **Threading.** Not established which thread runs graph load, or whether two actors can load the same rig at once. The mutex covers both.
- **Other readers of the bone-to-node table** (`0x161B790`, `0x161BB00`, `0x1628A00`, `0x16240F0`) were not checked for null handling.
- **Read-back after rebuild** (`0x1622190`) copies node locals into the pose for every table entry with no capacity check. It is safe only if the output buffer was sized from the grown skeleton, which design piece B guarantees by ordering.
- **Bone LOD.** With `BSBoneLOD` data on a skeleton, the driven bone count is cut from the top at distance, so appended bones freeze first. Probably acceptable.
- **Another early reader.** A second user of the hkx resource database (`0x6026F1`) was not traced. If it hands out a skeleton before the hook, that actor would see the short version.
- **Ceiling margin.** Float-slot and attribute counts were not measured. Use 146 for the third-person human.
- **Mirroring.** The pair-table read after the map has no bounds check. The pair map is identity-filled for all bones at construction, so appended bones mirror to themselves.
- **OAR notes to correct later.** `HavokTypes.h` has one array too many in `hkbCharacterStringData`. Lane C sees the animation control built in clip vtable slot 7, while OAR names slot 4 as Activate. Neither was resolved.

## Suggested order of work

1. Track remap for one OAR-replaced clip, with a hand-written map. Proves piece D and the per-frame read in game.
2. Rig registry from archives, and automatic remap by source 2 and source 4. At this point ZeX clips and weapon-lineage clips both play correctly on whichever skeleton is installed, for the bones that skeleton has.
3. Skeleton extension on OG, with one test bone and one test mesh node. Then NG and AE.
4. Text-file declarations, budget policy 1, and the toolkit's export-skeleton generator.
5. Exporter writes bone names into annotation track names.
6. Shared slots, if the budget turns out to matter in practice.
