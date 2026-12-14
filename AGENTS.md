# Library

## Project knowledge

- Start with Apollo. Read the current chat handoff, look up the `agent-workflow` tag and open the records relevant to the task. Use `library:desktop-stack` for the project overview.
- Keep decisions, constraints, research findings and unfinished goals in Apollo. Update the owning entry with evidence when behavior changes. Keep the handoff current when the user adds work mid-task.
- Maintain the architecture in `architecture/*.c4`. Verify changed views in Daedalus. `currentDesktop` shows what runs today. The `managed` proposal describes the intended system.
- Write Markdown for readers who need it. Avoid duplicate research journals and task lists.

## Working here

- Keep shipping UI artwork in `resources/`. Use lowercase, hyphenated names grouped by component. Keep raster pairs together with Qt's `@2x` suffix. Record renames in Apollo `library:resource-names`.
- Use ignored `./research/` for working files, downloads, raw extractions, unused artwork, builds, captures, caches and disposable test libraries. Leave the live library, import source and cloud backup alone unless the user asks to change them.
- Target KDE on Wayland. Use `make`, `make test` and `make run`. Inspect rendered frames for UI changes. Stage install checks with a prefix under `./research/`.
