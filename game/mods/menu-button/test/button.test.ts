// The pause menu button's test, on the fake game (ReLink.exe mod test game/mods/menu-button): the mod starts without
// a fault. The button on the page and its press are the game side's (game_core::pause_buttons' tests).

import type { Tests } from "relink/testing";
import { pauseMenu } from "relink/game";

export default {
  "the mod starts": async (game, assert) => {
    await game.frames(2);
    assert.equal(typeof pauseMenu.addButton, "function");
  },
} satisfies Tests;
