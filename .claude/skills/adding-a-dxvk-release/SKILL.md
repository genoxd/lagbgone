---
name: adding-a-dxvk-release
description: Use when a new DXVK or DXVK-Sarek release is out and lagbgone should support it, when lagbgone says "no heat haze fix" or "no smaller spell particles" under an official release of either, or when src/dxvk_builds.h needs an entry for a release.
license: MIT
---

# Adding a DXVK release

## Overview

lagbgone lifts two refusals of DXVK (`src/dxvk_rules.cpp` says which, and why) and only in builds it knows byte for
byte: the official 32-bit files of a release, one entry each in `src/dxvk_builds.h`. Every release is compiled anew,
so every release needs its own entry. `tools/dxvk_rules.py` makes the entry from the release's own files. Any other
build (a later release, a distribution's own build) is left alone.

A release of the fork DXVK-Sarek goes the same way with the fork's name before its version: `sarek-1.14.2`
wherever a command here names a release. The tool downloads it from the fork's GitHub page.

- The table is written by the tool. Never type, edit or delete an entry by hand.
- An entry is found, not forced. `NOT FOUND` means the release has a test in a new form; a pattern loosened until it
  matches changes the wrong bytes in somebody's game.
- An entry is kept only when the game has run under that release with it. No proof, no entry.
- Commit when the maintainer says so. Never push, never install.

## Steps

Every command runs in the repository's folder.

**1. The output folder, before anything else.** Builds and downloads go to `$LAGB_BUILD_DIR/out`, and without the
variable that is the repository's own folder.

    export LAGB_BUILD_DIR=/a/folder/outside/the/repository

Where `tools/dxvk_test.py` exists (the maintainer's machine; the test tools are not in the public repository), it
names the folder: `export LAGB_BUILD_DIR="$(python3 tools/dxvk_test.py folder)"`. A shell that does not keep
variables from one command to the next needs the export at the head of every command.

**2. The entry.** `python3 tools/dxvk_rules.py add 3.3` downloads the release from DXVK's GitHub page and prints
what it found. A release downloaded earlier is not downloaded again: its files under `$LAGB_BUILD_DIR/out/dxvk`
are used as they are.

| It prints | Then |
|---|---|
| two tests found, `N builds, 3.3 among them` | go on |
| `NOTE: ... has N rules`, or `neither test is in this build` | not an error. Step 4 decides whether the release still refuses anything. Tell the maintainer. |
| `NOT FOUND: ...` | see "When the tool says NOT FOUND" |
| `NOT DONE: ... raise kDxvkRuleBytesMost` | raise it in `src/dxvk_rules.cpp` as the line says, run `add` again |

Then `python3 tools/dxvk_rules.py check` (a line an entry: each must say `as the files are`, or `not downloaded`
for a release whose files are not on this machine) and `git diff src/dxvk_builds.h` (nothing but the new entry;
nothing at all means the last commit holds this entry already: say so, and prove it all the same).

**3. Build.** `./build.sh` makes the release engine, `$LAGB_BUILD_DIR/out/_lagbgone.dll` (its head lists what it
needs: `i686-w64-mingw32-g++`, Lua 5.1's headers). It must print `engine : ...` and no warning.

**4. Prove it.** With the maintainer's test tools:

    ./deploy.sh shipped-lua > "$LAGB_BUILD_DIR/out/lagbgone.lua"
    python3 tools/dxvk_test.py works "$LAGB_BUILD_DIR/out/_lagbgone.dll" "$LAGB_BUILD_DIR/out/lagbgone.lua" 3.3

Only the new release: the other entries did not change. The run takes about 3 minutes and uses the machine: it
closes the test client and launches it again (the launcher presses keys in the game window for a minute and a
half), and for the length of the run the release's files lie beside the game, where any game client started
meanwhile would load them. At the end it puts back what was there. The build is loaded from a copy in Windower's
`addons/lagbgone_test`, which stays there; the installed add-on is not changed. Being asked to add a release is
leave to do this. It refuses to start while another game client or another test run is going: then stop and ask
the maintainer. Never close a game client yourself and never send one anything.

The run prints a release's result when the release is done, nothing before. Where a shell command may not run that
long (step 5's run is longer still), start it in the background with its output in a file under
`$LAGB_BUILD_DIR/out`.

Proof is these three lines (a `client ... up` line comes before them), the first quoted whole in the report:

    PASS  3.3    ... in the table as 3.3; its rules 2, in force 2, ... status: no problems found; ...
    VERDICT: PASS
    beside the game is what was there before the run (...): yes

`FAIL` names the check that failed. `the client did not come up twice: ...` (the tool launches a second time by
itself) ends with Wine's own fault line: a game that ends before its character is logged in has no add-on loaded
yet, so that is DXVK and Wine, not the entry. Report what the line says. Do not run it again in the hope that it
passes, and do not change the test. Without a pass: `python3 tools/dxvk_rules.py remove 3.3`, tell the maintainer
why, and stop: steps 5 and 6 are for a release that passed.

The last line is printed after a `FAIL` too. If it is missing or does not end in `yes`, the files beside the game
are not what they were: stop and tell the maintainer at once.

Without the test tools: put the release's 32-bit `d3d8.dll` and `d3d9.dll` beside the game, copy
`prebuilt/lagbgone` into Windower's `addons` with your `_lagbgone.dll` as its `libs/_lagbgone.dll`, load it,
and type `//lagbgone`: it must say `no problems found`. Cast Fire and look at it.

**5. Speed beside the release before it** (the maintainer's test tools; without them there is no timing: say
so). About 13 minutes a release, 26 for the two; the run uses the machine as step 4's does and ends with the
same last line. The release before it is the newest earlier release that the table holds, of DXVK itself for a
DXVK release and of the fork for a fork's: under a release without an entry lagbgone leaves the haze fix off, and
the numbers would not compare. Where the table holds none, there is no timing: say so.

    python3 tools/dxvk_rules.py get 3.2        # downloads it if it is not there; the table is not touched
    python3 tools/dxvk_test.py times "$LAGB_BUILD_DIR/out/_lagbgone.dll" "$LAGB_BUILD_DIR/out/lagbgone.lua" 3.3 3.2

Under each release in turn, with lagbgone loaded, it casts five spells three times and then prints that release's
table, `slowest single frame of each cast, fps`: a spell's three numbers, then their lowest and their middle. So
there are two tables, the first in the middle of the output. Report both as printed. Never an average, and no
verdict of yours on top: under one and the same release a spell's casts can differ by a quarter.

One more run only where, for some spell, all three numbers under the new release are below all three under the
release before. Then run it once again with the two releases in the other order (`times ... 3.2 3.3`: the tool
takes them in the order given and always casts all five spells), report those two tables too, and say whether
that spell's three numbers were again all below the other release's three.

**6. What else changes, and what does not.**

- `prebuilt/lagbgone` is the build of the source. After step 4's pass, on the maintainer's machine, run
  `./deploy.sh prebuilt`.
- `README.md`: its Requirements say which DXVK releases are supported. Its wording is the maintainer's: put the
  changed line to him in the hand-over, and do not edit it before his word.
- Not yours: the add-on's version number, what the add-on tells the player, and `./deploy.sh` without a word
  after it (it installs into the add-ons folder).

**7. Hand over.** Show `add`'s output, the `PASS` line, every timing table, whatever step 2's table says to tell
the maintainer, and the README line you propose. On the maintainer's word, one commit of everything that
changed: the entry, `prebuilt/`, the tool or `src/dxvk_rules.cpp` if they changed, the README line he agreed to.
Its message says what was added and what the run showed, and nothing else.

## When the tool says NOT FOUND

The tool knows each test in the forms earlier releases compiled it to (`VERSION_TEST`, `FLAG_TESTS` and
`depth_rule` in `tools/dxvk_rules.py`; the comments spell the instructions). A new form is found the way those
were. `python3 tools/dxvk_rules.py show FOLDER` repeats the search on any folder without writing, and on the
release before gives the place to compare with.

**The shader test** (`the "Direct3D 8 game" test: N places ...`, or `... in a form this script does not know`):

1. `strings -a d3d9.dll | grep 'Unsupported PS version'`: the text names the function that refuses.
2. Read that function in DXVK's source at the release's tag (`src/d3d9/d3d9_device.cpp`): the device serves a
   Direct3D 8 game, and the shader's version is above 1.4, so it fails.
3. In `i686-w64-mingw32-objdump -d -M intel d3d9.dll` find where the text's address is used, the jumps into that
   block, and before them the read of the "Direct3D 8 game" flag with its `je` (`0f 84`) past the version compare.
4. That `je` is the rule: `90 e9` in its place takes the jump always and leaves the test every Direct3D 9 program
   gets. Add the form to `FLAG_TESTS`: the error text, and the bytes with `.` for each register, offset and
   distance, `(?P<jump>...)` around the `je`. The tool demands that it matches once and that the jump lands on a
   compare and a jump-if-below. Keep both demands.

**The depth test** (`the depth test: N compares with INTZ ... M tables ... fit`): the tool looks for the Direct3D 8
device's table of 97 methods in which methods 20, 21, 22, 25, 26 and 27 each compare a format with `INTZ` once.
Method 20 is CreateTexture, and its compare is the rule: `INTZ` becomes `DF24`, which the same list refuses, so
INTZ alone gets through. Read `src/d3d8/d3d8_device.cpp` and `src/d3d8/d3d8_format.h` at the tag. If the list is no
longer compiled into each method (one shared function, a lookup), a change there reaches more than CreateTexture:
that is the maintainer's decision. Stop and ask.

After a change to the tool: `add` the release, `check`, and `add` every other downloaded release again;
`git diff src/dxvk_builds.h` must still show the new entry and nothing else. Show the maintainer the new form
with the bytes of both releases before it is committed. A test that changed in meaning, not in form: stop and ask.

Meanwhile `python3 tools/dxvk_test.py unknown <engine> <lua> "$LAGB_BUILD_DIR/out/dxvk/dxvk-3.3/x32"` shows that
the release without an entry is left alone, and what the player is told under it.

## Common mistakes

| Mistake | Instead |
|---|---|
| `add` before `LAGB_BUILD_DIR` is set | the files land in the repository's folder: delete that `out/dxvk`, set it, run again |
| testing with a debug engine or `lua/lagbgone.lua` | the release engine and `deploy.sh shipped-lua`: what a player loads |
| running every release "to be safe" | the new release only; `git diff` shows the others unchanged |
| reading `the client did not come up` as the entry's fault | read Wine's fault in the line; the add-on was not loaded |
| "3.3 is 4% slower" from one cast, or from an average | the three numbers of both releases; the other order only when all three are below all three |
| removing an entry in an editor, restoring the table with git | `python3 tools/dxvk_rules.py remove 3.3` |
| committing, installing or rewording the README to finish the job | hand over and wait for the word |
