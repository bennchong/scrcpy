# Codebase analysis notes

These notes summarize how the scrcpy source tree is organized and how its parts
fit together. They are meant as a starting point for future analysis and feature
work. The user-facing docs in [`doc/`](..) cover usage. The existing
[`doc/develop.md`](../develop.md) has more detail on a few low-level topics.

| File | Contents |
|------|----------|
| [overview.md](overview.md) | What scrcpy is, repository layout, the client/server split, the build system |
| [client.md](client.md) | The C client (`app/`): startup, threads, pipelines, traits, the input path, module index |
| [server.md](server.md) | The Java server (`server/`): startup, capture/encode, control injection, package index |
| [protocol.md](protocol.md) | Sockets, stream framing, control and device messages |
| [build-and-test.md](build-and-test.md) | Building, running and testing locally (including in a headless container) |
| [automation.md](automation.md) | The automation feature (click recording with expected result screenshots, replay with screenshot verification, GUI panel) |

Snapshot: scrcpy **v5.1** (`meson.build` / `server/build.gradle`), about 24k
lines of C in `app/src` and about 100 Java source files in `server/src`.
