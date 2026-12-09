# AI Agent Guardrails — READ BEFORE MAKING ANY CHANGE

Hollycast is a fork of [flycast](https://github.com/flyinghead/flycast) (git remote `flycast`).
The fork must stay easy to merge from upstream. Every edit outside the fork's home
directories increases future merge conflicts.

## Where changes belong

Primary (edit freely):
- `core/hw/maple/`
- `core/linux/`
- `core/ui/`

Everything else (emulation core, renderers, audio, `shell/`, build files, etc.) is
upstream territory. Only change it when there is no reasonable alternative, and then:
- Keep the diff as small as possible (a hook/call-out line, not a rewrite).
- Put new logic in **new functions or new files** inside the primary directories, and
  call into them from the minimal hook. Prefer adding over modifying existing code.
- Do not reformat, reorder, rename, or clean up upstream code. No drive-by fixes.
- Do not move or rename upstream files.
- If an upstream-territory change seems necessary, say so explicitly in your summary
  and explain why the primary directories were insufficient.

## Dear ImGui rules

Use only the **public** ImGui API. Internals easily drift into inconsistent state and
take the code off the happy path.

- Avoid `imgui_internal.h` and anything from it: `GetCurrentWindow()`, `WorkRect`,
  `ImGuiContext` / `GImGui` fields, `window->DC`, `ImGuiWindow` members, etc.
- Prefer public equivalents: `GetWindowPos()`, `GetWindowSize()`, `GetWindowWidth()`,
  `GetContentRegionAvail()`, `GetCursorScreenPos()`, `GetItemRectMin()/Max()`,
  `GetWindowDrawList()`, `GetMainViewport()`, etc.
- If a public API truly cannot do the job, ask the user before using an internal.

## Git workflow

- Always branch from `dev` and merge back into `dev`.
- `master` is reserved for the release train. Never branch from, commit to, or merge into it.

## General

- Match the surrounding code style; comment only where clarification is needed.
- Don't add dependencies or build-system changes unless required, and keep them minimal.
- Before finishing, review `git diff --stat` and confirm files outside the primary
  directories are untouched or trivially small.
