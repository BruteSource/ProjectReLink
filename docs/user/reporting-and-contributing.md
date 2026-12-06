# Reporting and contributing

## Not sure it's a bug?

[Ask on ReLink's issues page](https://github.com/pixl27/ProjectReLink/issues) first: the team and other players are there, and someone may know the
fix already. Check [common problems](common-issues.md) and [search the reports](https://github.com/pixl27/ProjectReLink/issues)
too.

## Report a bug

Open a [new report](https://github.com/pixl27/ProjectReLink/issues/new) and include:

- **The version:** the first line of `relink_log.txt` (in the launcher, **Settings → Troubleshooting → Open logs**).
- **Your PC:** the operating system, the graphics card and its driver version.
- **What happened,** and where in the game, with the steps to make it happen again if you can.
- **`relink_log.txt`** from the run, and a screenshot or a short video.

**Gameplay → Bug report** in the menu (<kbd>F1</kbd>) gathers all of it in one press, into a new folder
`bug-reports/<date>_<time>` in the [game folder](updates-and-saves.md#where-the-files-go), and opens that folder:

- `report.txt`, with the report form's answers (the version, where you are, your graphics card and driver, CPU, RAM and
  system, the menu options and switches you changed) and a link that opens the form with them filled in;
- `relink_log.txt` (this run's log so far) and `relink_log.1.txt` (the run before's, which has the crash if the game
  crashed last time);
- `picture.png`, the game's picture without the menu.

Your home folder and user name are taken out, and nothing else goes in: no saves, no game files, not your settings
files. Nothing is sent: open the form, write what happened, and drag the folder's files into it. Never attach game
files, keys or saves.

If the problem is that the game runs slowly or stutters, [report slow performance](performance-report.md) shows how to
have the game measure itself first.

## Send your pipeline list

The build prepares every pipeline on the game's list of known ones. One not on the list yet is built the first time the
game needs it, which stutters. Every player's list adds to it. To send yours:

1. In the game, open the menu (<kbd>F1</kbd>), go to the **Debug** tab, open **Developer** and choose **Save my pipeline list**.
2. It saves `relink-pipelines-<date>.zip` in your Downloads folder, copies a filled-in report to the clipboard and
   opens the [Submit your pipelines](https://github.com/pixl27/ProjectReLink/issues) issue.
3. Attach the zip to a comment there, paste the report and say where you played.

The zip holds only shader hashes, formats and draw state, and the report (the version, your system, GPU and driver, and
your graphics settings): no game code, game data or personal information.

## Improve the documentation or the code

Read the [contribution guide](../../CONTRIBUTING.md) and the [developer docs](../dev/README.md), then send a pull request
on [GitHub](https://github.com/pixl27/ProjectReLink). For this site, see the
[website instructions](../../website/README.md). Questions are welcome on Discord.
