## Command-line control (samctl)

Every SAM, GUI or `SAM --headless [--server <name>]`, runs a `ControlServer` (`src/controlserver.h/.cpp`):
a `QLocalServer` (named pipe on Windows, Unix socket on Linux) named `sam-control-<user>`
(`ControlServer::DefaultName()`, `UserAccessOption`, so other users of the machine are kept out).
`samctl` (`tools/samctl/`, a console exe) attaches to the user's open SAM window, or starts
`SAM --headless` (offscreen platform, no display needed) and drives that one.

Commands drive the UI generically by name: widgets, `QAction`s, canvas mouse in scene coordinates,
keys through the window system (so shortcuts fire), modal dialogs. Every Designer handler runs
unchanged; there is no per-feature code. While a client is attached, the user's own GUI actions are
echoed to it as the commands that replay them.

### samctl

```
samctl [--attach|--headless] [--sam <path>] [--verbose] [-c <command>]... [script|-]
```

| Option | Meaning |
| --- | --- |
| `--attach` | Only attach to an open SAM window; exit 2 if there is none. |
| `--headless` | Always start a new headless SAM, even if a window is open. |
| `--sam <path>` | SAM executable to start (default: `SAM.exe`/`SAM` next to samctl). |
| `--verbose` | Show the headless SAM's own output (discarded otherwise). |
| `-c <command>` | Run a command (repeatable, in order, before any script). |
| `script` / `-` | File of commands, one per line; `-` is stdin. |

- Without `--attach`/`--headless`: attach if a window answers within 500 ms, else start headless.
  The headless SAM serves a private name (`sam-ctl-<samctl pid>`), so it never clashes with a window.
- Exit codes: 0 ok, 1 a command failed (or a script/stdin cannot be read), 2 no SAM / cannot start,
  3 connection lost.
- **Script semantics**: stops at the first `err`; blank lines and `#` lines are skipped. samctl first
  sends `cwd "<its own directory>"`, so relative paths in commands (`save out.sam`) are the user's,
  not SAM's. A script that ends with a dialog still open fails with exit 1.
- **Interactive mode**: stdin is a terminal and there is no `-c` and no script. Prints replies and the
  echoed GUI actions; end with Ctrl+D (Ctrl+Z Enter on Windows). Record a session with
  `samctl --attach > session.txt`, replay it with `samctl session.txt`.
- A headless SAM quits when its last client leaves, but only after running exports finish (it polls
  `Busy()`); it quits after 30 s if nobody ever connects. It quits with `QCoreApplication::exit()`,
  never `quit()`: Qt 6 `quit()` closes the windows first, and `MyMainWindow`'s unsaved-changes
  prompt would then wait for an answer nobody gives (unsaved edits are dropped, as the script chose).
- Windows: `samctl.exe` sits next to `SAM.exe`. Linux AppImage: `./SAM-x86_64.AppImage samctl ...`, or
  start the AppImage through a symlink named `samctl` (`installer/linux/AppRun`).

### Protocol

UTF-8 lines over the socket. A command line is tokenized like `QProcess::splitCommand()`: double
quotes group, a literal quote is three quotes in a row, **backslashes are not escapes** (Windows paths
pass through). `ControlServer::Quote()` is the inverse for one token.

Server lines:

| Line | Meaning |
| --- | --- |
| `ok [payload]` | Command done. `get`, `list`, `state`, `cwd` carry a payload. |
| `err <message>` | Command failed. |
| `event <command>` | A recorded GUI action (never sent for a client's own commands). |
| `modal <Class> "<title>" ["<text or popup entries>"]` | The command in flight waits on a dialog or popup menu. Send `dialog ...` or `click "@entry"` next. Popup entries are joined with ` \| `. |
| `closed` | That dialog went away. |
| `info "<title: text>"` | A headless message box nobody answered, auto-closed with its escape (else default) button. |

**Replies are last-in first-out around a modal**: the command that opened a dialog replies only after
the command that closed it. Reason: commands run from `ProcessPending()`, queued out of `readyRead`
(Qt does not re-emit `readyRead` while its slot runs), so the `dialog ...` line that arrives while a
command blocks in a dialog's `exec()` is run by a nested `ProcessPending()` from the dialog's own event
loop. samctl keeps a stack of in-flight commands (`RunScript()`): `modal` marks the top as waiting, `closed`
clears the innermost waiting one, and it sends the next line only while the top is waiting.

### Addressing targets

| Form | Example | Use |
| --- | --- | --- |
| `objectName` | `addFrameBtn` | Any named widget or action. |
| `parent/name` | `FfmpegExport/label` | Disambiguates when a name is not unique (error otherwise). |
| `Parent/QClass[i]` | `Widget/LayerOptionsDialog[0]/QSpinBox[0]` | Unnamed widget: index among direct children of that class. |
| `@text` | `"@Select inverse"` | Unnamed `QAction` by its text, `&` mnemonic stripped. |

Resolution order: the open popup, the open modal dialog, the main window, other visible top-level
windows. The first with exactly one match wins; several matches inside one is an error that names where
they are. After the first segment a name matches at any depth, `Class[i]` only among direct children.
`list` prints the address (`PathOf()`) of everything.

### Commands

| Command | Effect |
| --- | --- |
| `click <target>` | Button click, action trigger (its menu's `aboutToShow` runs first; hidden/disabled = `not available`), entry of an open popup, or a real click on any other widget. |
| `set <target> <value>` | Slider (`setSliderDown` around `setValue`, so `sliderPressed`/`sliderReleased` handlers run), spin box and line edit (also `editingFinished`), combo (`activated`; index or text), key field (`QKeySequenceEdit`; portable text such as `Ctrl+U`), checkable button/action/group box `on\|off`, tab widget index. |
| `get <target>` | The value `set` takes. |
| `select <list> <row> [mods]` | Real click on a list row. |
| `dblclick <list> <row> [mods]` | The SECOND click of a double-click, as recorded: a `select` on the row comes first. |
| `rclick <target> [row] [mods]` | Right click (context menu). |
| `mouse press\|move\|release\|click\|dblclick <x> <y> [left\|right\|middle] [shift+ctrl+alt+meta]` | Canvas input in scene coordinates; scrolls the point into view if needed. `mouse dblclick` follows a `mouse click`, same as `dblclick`. |
| `wheel <x> <y> <delta> [mods]` | Wheel on the canvas (120 = one notch). |
| `grab <file.png> [target] [x y w h]` | Save the canvas as shown (handles included) or a widget; x y w h crops it (scene coordinates on the canvas, pixels on a widget). Makes the manual's pictures. |
| `key <QKeySequence portable text> [target]` | Through the window system: `Delete`, `Ctrl+Z`, `"Ctrl+C, Ctrl+V"`. Target defaults to the canvas. |
| `dialog accept\|reject` | Close the open modal dialog. |
| `dialog button <StandardButton name or text>` | Click a button (`Yes`, `Save`, or its visible text). |
| `dialog file <path> [file type substring]` / `files <path>...` | Fill a `QFileDialog` (paths relative to `cwd`). |
| `dialog text <s>` / `int <n>` / `double <x>` / `color <#[aa]rrggbb>` | Fill an input/color dialog and accept. `text` decodes `\n` and `\\`. |
| `answer <dialog subcommand>` | Queue an answer for the next modal that opens during a command. |
| `list [widgets\|all\|actions\|dialog]` | JSON: `target`, `class`, `enabled`, `visible`, `value`, `text`. `all` includes hidden widgets (other tabs). |
| `state` | JSON: `frames`, `current_frame`, `layers`, `path`, `width`, `height`, `undo_index`, `undo_count`. |
| `wait` | Until no export thread and no encoder process runs. |
| `cwd [dir]` | Directory for relative paths; no argument prints it. |
| `quit` | Headless: quits SAM. Attached: drops this client. |

Aliases (built from `answer` + `click` in `Run()`/`Macro()`; a click that leaves its answer unused is an
error):

| Alias | Expands to |
| --- | --- |
| `new` | answer `Yes`, click `actionNew_Blank_Animation` |
| `open <f>`, `save <f>`, `import-figure <f>` | answer `file <f>`, click the matching menu action |
| `export-images <f>` | as above, then `wait` |
| `export-video <f.mp4\|avi\|wmv\|gif>` | format radio button, answer `file`, `selectFolderBtn`, `exportVideoBtn`, `wait` |
| `undo`, `redo` | click `undoBtn` / `redoBtn` |

### Recorder

Recorded signals are the ones only the user causes, so a handler that changes a control by itself is
not echoed:

- `clicked` (buttons), `triggered` (actions), `sliderReleased`, combo `activated`, line edit
  `editingFinished`, key field `editingFinished`, item view `clicked`/`doubleClicked`, `tabBarClicked`, group box `clicked`,
  `customContextMenuRequested` (as `rclick`).
- Spin box and slider `valueChanged` only while the control is focused or under the mouse (`ponytail:`
  heuristic in `Hook()`; upgrade: `actionTriggered`).
- Canvas press/release/dblclick, `move` only with a button down, wheel, keys on the view, and
  `QShortcut` activations as `key`.
- `QFileDialog`, `QInputDialog`, `QColorDialog`, `QMessageBox` are recorded as ONE `dialog` line when
  they close (`RecordDialog()`), not as their inner widgets.
- Commands a client sends are never echoed (`executing > 0`).

**Ordering.** Qt calls the recorder's slots AFTER the handlers Designer connected first, so a click that
opens a dialog runs its handler, and the dialog closes, before the click is reported. `Echo()` therefore
defers lines that answer something still on screen (a modal's widgets and result, a context-menu entry)
or arrive while a modal/popup is open. `FlushDeferred()` sends them right after the next undeferred
line (the opener), or from an idle timer when no opener follows (a dialog opened by a canvas click).
Do not reorder `Echo()`/`FlushDeferred()` without replaying a recorded session that opens dialogs.

### Platform notes

- `Qt::AA_DontUseNativeDialogs` is set while a client is attached and always when headless: native
  dialogs have no widgets a command could fill or the recorder read (`UpdateNativeDialogs()`).
- Headless on Windows sets `QT_QPA_FONTDIR` to `%WINDIR%/Fonts` (`src/main.cpp`): the offscreen
  platform's FreeType font database is otherwise empty and text sticks lose their font. Glyph
  rendering may differ slightly from the GUI's.
- The offscreen plugin is shipped explicitly: `build-installer.ps1` copies `qoffscreen.dll` into
  `platforms\`; `build-appimage.sh` passes `EXTRA_PLATFORM_PLUGINS=libqoffscreen.so` and
  `installer/linux/bundled-libs-covered` has its line.
- Windows-only menu entries are hidden on Linux, so clicking them answers `not available`.
- CI (`.github/workflows/linux.yml`) runs a headless smoke test from the AppImage and checks the saved file.

### Keep it scriptable

- Give every new widget and action an `objectName`: unnamed ones get fragile `Class[i]` addresses that
  shift when siblings are added. Names built in code carry a panel prefix (`draw*`, `vector*`, `text*`,
  `vertex*`, `transform*`, `layerOpt*`; the shared layer section takes it from `LayerPanelOps::name`) and
  must be unique in the whole window: a hidden panel or a closed dialog is still searched, and a duplicate
  makes both names ambiguous. Naming a widget never breaks an old `Class[i]` address (it counts every
  sibling of that class, named or not).
- A new modal must be a `QDialog` (or a Qt standard dialog), or `dialog`/`answer` cannot reach it.
- A value control should commit on a user-only signal the recorder hooks (see the list above), or its
  change is not recorded and `set` does not run the commit.
- Known `ponytail:` limits in the code: the focus/hover heuristic for `valueChanged`, hover is not
  recorded, `PathOf()` does one `Resolve()` per ancestor (the slow part of `list`).

### Known limits

- No hover recording (previews that follow the mouse are not replayed).
- One SAM window serves the default name; a second one runs without a server.
- A `dialog` answer for a native dialog is impossible (hence the attribute above).
- Tree views address rows by top-level row only.

### Testing

Characterization slot `ControlServerDrivesTheUiAndRecordsTheUser` in `tests/tst_characterization.cpp`
(it calls `Execute()` and listens to `Echoed`; no socket). Manual end-to-end check, no display needed:

```
samctl --headless -c "click addFrameBtn" -c "click drawBtn" -c "mouse click 100 100" -c "mouse click 100 200" -c "save out.sam" -c state
```
