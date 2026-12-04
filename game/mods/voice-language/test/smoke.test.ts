// Voice language's smoke test, on the fake game (ReLink.exe mod test game/mods/voice-language): it starts and runs
// with no fault. It has no settings; its hooks are the Rust crate's.

import type { Tests } from "relink/testing";

export default {
  "it starts and runs with no fault": async (game, assert) => {
    await game.frames(3);
    assert.deepEqual(game.faults, [], "no fault");
  },
} satisfies Tests;
