# Offsets format

Each game has default offsets in `games/<name>/offsets.json`, built into the DLL. A `mod_offsets.json` next to the game overrides them entry by entry. Comments (`//`) and trailing commas are allowed.

See `examples/offsets/` for a v1.0 file and the v1.1 file the runtime wrote after healing it. Load both in the Patch Diff tab to compare them.

## Top level

```jsonc
{
  "version": 2,
  "game": "example-native",
  "game_build": "1.0.0",
  "targets": [ ... ],   // functions and globals found by anchors
  "rvas":    { ... },   // fixed offsets and pointer chains
  "structs": { ... },   // field layouts for the Native explorer
  "unity":   { ... },   // Unity fields, properties and methods by name
  "unreal":  { ... },   // GObjects / GNames anchors, layout, bindings
  "godot":   { ... }    // SceneTree anchor and node offsets
}
```

## targets

```jsonc
{
  "name": "Player.TakeDamage",
  "module": "Game.exe",                      // optional, the main exe by default
  "site": { "kind": "entry", "verify": "53 48 83 EC ??" },
  "resolve": { "rip": true, "deref": false, "add": 0 },   // optional
  "anchors": [
    { "kind": "sig", "pattern": "53 48 83 EC 30 48 89 CB 48 8D 05" },
    { "kind": "string_xref", "string": "PLAYER_TAKE_DAMAGE" },
    { "kind": "aob", "pattern": "29 53 10 8B 43 10", "yields": "owner" }
  ],
  "seen": { "build": "1.0.0", "site": "0x1010" }
}
```

Anchor kinds:

| Kind | Finds |
| --- | --- |
| `sig` | A function that starts with this pattern |
| `aob` | A pattern anywhere in code. `yields`: `site` (the hit, default) or `owner` (the function around it) |
| `string_xref` | Functions that reference this string. `yields: "site"` gives the reference itself |
| `rtti_vfunc` | `class` + `index`: a virtual function from an MSVC RTTI vtable |
| `target` | Another target by `name` |
| `rva` | A fixed RVA |

Any anchor can add `offset` and `hops` (`[{ "callers": 1 }]` or `[{ "callees": 2 }]`) to walk the call graph.

Patterns use hex bytes with `?` or `??` as wildcards.

`site.verify` checks the bytes at the result. `site.kind: "pattern"` searches inside the found function instead.

## How repair works

1. Every anchor runs and votes for an address.
2. A match is **strong** when two or more anchors agree on it. It is also strong when it is the only candidate and one of these holds: `site.verify` or a `site.kind: "pattern"` search passes, one pattern finds it both as written and loosened, or it is the only match of a loosened pattern and close to `seen`. A pattern listed twice counts as one anchor.
3. If the result is not where `seen` says, the target is **Healed**.
4. Unless an anchor still finds it at `seen`, the runtime also loosens the patterns (wildcards over displacements and immediates) and scores the candidates.
5. With `repair_policy=auto` (default), one strong candidate is applied live. With `ask`, or when there are several candidates, the target is **Pending** and the Offsets & Log page lets you pick.
6. When you pick a match and press Save, `seen.approved` records the anchors that found it. That choice wins on later starts while one of those anchors still finds it at `seen.site`. Once none does, the target is **Pending** again, even with `repair_policy=auto`.
7. After a repair, the runtime writes `mod_offsets(YYYY-MM-DD_HH-MM-SS).json`. Nothing is written to `mod_offsets.json` until you press **Save** in the dashboard.

Statuses: `ok`, `healed`, `pending`, `broken`. A broken target returns `0` from `targets::address()`. Features and hooks that use it turn off with a reason instead of crashing.

The repair policy covers `targets` and `rvas`, which are matched on the game's code. A renamed `unity`, `dotnet` or `unreal` member has only its similar name to go by, so it is **Pending** under both policies until you pick it. Nothing is read, written, called or skipped through it before then, and features that use it say that it needs your approval. Press **Save** after picking to keep it.

## rvas

```jsonc
"Player.Health": { "from": "World.Instance", "rva": "0x0", "chain": ["0x8", "0x10"], "type": "int32" },
"Game.Speed":    { "module": "Game.exe", "rva": "0x2A1F30", "type": "float" }
```

`chain` follows pointers: `[[base]+0x8]+0x10`. The last offset is added, not followed.

A raw `rva` is not checked after a game update: it stays `ok` as long as the address can be read, even if something else is there now. Use a target with anchors, or `from` a target, for anything that moves between builds.

## structs

```jsonc
"Player": { "size": "0x28", "fields": { "health": "0x10 int32", "name": "0x18 ptr" } }
```

Types: `int8`..`int64`, `uint8`..`uint64`, `float`, `double`, `bool`, `ptr`, `string`, `wstring`.

## unity

```jsonc
"Player.Health": { "assembly": "Assembly-CSharp", "ns": "", "class": "PlayerHealth", "field": "currentHealth" },
"Player.Gold":   { "class": "Wallet", "ns": "Game.Economy", "property": "Gold" },
"Player.TakeDamage": { "class": "PlayerHealth", "method": "TakeDamage", "params": 1 }
```

Found by name at runtime. If a member was renamed, the runtime suggests a close match, limited to the same type when the entry has `type`. You approve it in Offsets & Log.

When two methods share a name and a parameter count, add `"signature": ["Single"]` (the parameter types in order) to pick one. Pinning a method from the Explorer adds it for you.

## unreal

```jsonc
"unreal": {
  "layout": "ue5",                          // turns detection off, see below
  "GObjects": { "anchors": [ ... ] },
  "GNames":   { "anchors": [ ... ] },
  "offsets":  { "UObject.ProcessEvent": "0x4C" },
  "bindings": { "Player.Health": { "class": "ExampleCharacter", "property": "Health" } }
}
```

Leave `layout` and `offsets` out unless detection fails. For Unreal 4 and 5, Seer measures the layout in the running game from types every game has, so it also handles versions and studio changes that no table lists. It finds `UObject.ProcessEvent` the same way. You can set only that one and keep detection on. In 64-bit Unreal 3 games Seer also measures the layout, but it does not find `UObject.ProcessEvent` there, so calling functions needs that one set by hand.

The layouts are `ue3`, `ue4.13` (to 4.19), `ue4` (4.20 to 4.22), `ue4.23` (and 4.24), `ue4.25` (to 4.27), `ue5` (5.0 to 5.2), `ue5.3` (to 5.6), `ue5.7` and `ue5.8`.

## godot

Only for Godot 4.0 and 3.x, or for a feature with an `offset`. Seer talks to Godot 4.1 and later directly.

```jsonc
"godot": {
  "version": 4,
  "SceneTree": { "anchors": [ ... ] },
  "offsets": { "SceneTree.root": "0x2B0", "Node.name": "0x190", "Node.children": "0x1A8" }
}
```
