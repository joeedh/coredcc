## 12. UI on path.ux
- path.ux stays TypeScript, in the page. coredcc is the one model: its datapaths, its history, its commands.
- **path.ux's own objects stay, as a facade over coredcc.** Its widgets and screens expect them:
  - a context with an `api`, a `toolstack` and a `screen`;
  - property metadata as `ToolProperty` objects;
  - path watching and resolve errors on `DataAPI`;
  - menus that run tool paths;
  - screens saved through nstructjs, which stays the format of UI state.
- What P6b step 11 showed: a property sheet from a coredcc layout, drawn with path.ux widgets, editing and
  undoing through coredcc. It wrapped four methods of `DataAPI` and covered four kinds of widget.
- **Changes path.ux needs,** which no track owned in the first draft and Track D now does:
  - a way to plug in a model;
  - a signal for the start and end of a drag, so one drag is one undo record. Sliders have had it since
    path.ux `cf153444` (2026-12-02). Still missing: the same for a vector's components (location, rotation,
    scale), and routing the signals to a plugged-in model (forgedcc's D1 plan, 2026-12-15);
  - unit text parsed by the model.
- Its node editor already has a seam for a host's commands (`editors/nodeeditor/delegate.ts`), which the
  shading network editor would use.
- Editors to write: viewport, property sheet, outliner, node editor. faberforge's are references, not ports.

### Visual design
What the window looks like is designed with the `frontend-design` skill (the plugin of that name, enabled in
forgedcc's and coredcc's `.claude/settings.json`; owner, 2026-12-02). The session that does the work invokes
it at these points, and not at others:
- **Once, when milestone 4 starts, before any UI code:** the application's design plan.
  - The brief first: who uses forgedcc, for what, and what the window's main job is. The session proposes it
    and the owner confirms it.
  - Then the skill's plan: a palette, typefaces and their roles, a layout concept for the shell, and the
    principles. The skill has the session check the plan for defaults it would give any application and
    revise those.
  - It is written in a forgedcc plan and shown to the owner before anything is built on it.
  - It becomes a path.ux theme (`scripts/core/theme.ts`), so the editors take their colors and type from one
    place. What path.ux's theme can't express is a Track D change.
- **For each editor, before its layout is written:** viewport chrome, property sheet, outliner, node editor.
  Each follows the application's plan and adds only its own layout.
- **While an editor is built:** the skill's critique, from screenshots of the running window.
- **For each workflow profile** (milestone 5): its screens, menus and what it leaves out. Two workflows are
  meant to look like different frontends of one application, and this is where that is decided.
- **For text a person reads, from the start:** UI names, descriptions and error messages follow the skill's
  writing section (name things as the user knows them; an error says what went wrong and what to do).
  - This applies before the window exists. Commands, properties and property sheets registered now, C3's
    blocks among them, are what the window will show.
  - `apiCatalog` gives an agent the same names and descriptions.
- **Not for:** Track D's step 1 (the model hook, drag signals and unit text), the recording webgpu.h and its
  player, spike S1, or the renderer. None of them decides how anything looks.
- The skill is written for web pages. Its advice on a page's opening section doesn't apply to an
  application window; its process, its restraint and its writing section do.

### Checking behaviour
The owner's, on 2026-12-22, relayed by path.ux's session and confirmed to this session: the frontend is
described in path.ux's UX model and checked by its checker. It applies when milestone 4 starts, and the
session that builds the window does it.
- **What it is:** an app's commands, the controls and keys that reach them, the state they read and write,
  and its pointer gestures, held as data. A checker reports which rules hold.
  - From the model alone: for example, that every command can be reached, and every gesture cancelled.
  - From snapshots of the running app: that what the model declares is true.
  - From recorded traces: behaviour over time, such as a refused command changing nothing.
- **Where to start:** path.ux's `documentation/uxmodel/index.md` (master `3390154b`), a guide in five pages.
  Its paint app (`paint/`) uses all of it and is the example.
- **For the window:**
  - Each editor is described in the model and checked from the first one on, not added afterwards.
  - forgedcc gets a gate of its own for it. The guide's `running.md` gives paint's as the pattern: findings
    are written as a text view and compared with a committed copy.
  - The guide's rule run over traces takes about 17 minutes for paint. forgedcc's plan has to fit its own
    inside the owner's limit of 10 minutes of local tests an hour (2026-12-21), or leave it to CI.
- **What the adapter can't read is declared by hand:** it reads tool buttons, bound widgets, menus and
  keymaps. Anything built from raw listeners is invisible until it is declared, and the viewport is likely to
  be that.
- **What it doesn't check:** what the app draws (colour, layout, clipped text). That stays with "Visual
  design" above and with screenshots.
- **Gaps in the system go to path.ux as PRs** (the owner, the same day), under Track D.
