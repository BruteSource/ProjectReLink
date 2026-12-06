// A button on the game's pause menu that opens the ReLink menu (the Insert menu).
import { pauseMenu } from "relink/game";
import { t } from "relink/i18n";
import settings, { changed } from "relink/settings";
import { changed as menuChanged, open } from "relink/settings-host";

let label = t("ReLink Options");
const button = pauseMenu.addButton({ label });
button.pressed.on(() => open());
// (Debug's Developer page: the button hidden or shown, at once)
const show = () => button.setVisible(settings.get("pause_menu_button") === true);
show();
changed.on("pause_menu_button", show);
// (the player's change of Menu language: a setting's, which `changed` says)
menuChanged.on(() => {
  const now = t("ReLink Options");
  if (now !== label) button.setLabel((label = now));
});
