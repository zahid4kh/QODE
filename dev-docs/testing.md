# Tests

`tests/` is one QtTest binary, `build/tests/qode_tests`, with a suite class per area. Run them with `scripts/test.sh`:

- `scripts/test.sh` builds QODE into `build/` (incrementally, as `compile.sh` does), then the tests into `build/tests`, then runs every suite headless. It stops the run after an hour (`QODE_TEST_TIMEOUT`, in seconds).
- `QODE_SUITE=Chat scripts/test.sh` runs only the suites whose class name contains the word (case-insensitive).
- `scripts/test.sh -- <QtTest args>` passes the arguments on, e.g. `-- -v2` or a test function name: `QODE_SUITE=InlineEdit scripts/test.sh -- rejectRestores`.
- `QODE_JOBS` sets make's parallel jobs (default 4, also honoured by `compile.sh`, whose default stays `nproc`). Building and running both go through `nice`.

The test binary does not compile QODE again: `tests/tests.pro` links every object in `build/.obj/` except `main.o`, and `POST_TARGETDEPS` relinks it when those objects change. So `build/` must be a complete build with the same Qt; `test.sh` makes sure of that.

## What the run sets up

`TestSupport::initEnvironment` (before the `Application` exists):

- the `offscreen` platform;
- a scratch HOME with its own XDG folders, so the user's settings, keys, chats and history are never read or written (`TestSupport::realHome()` is the real one, for tools installed there);
- `ANTHROPIC_API_KEY=sk-ant-test-0000` and `ANTHROPIC_BASE_URL` pointing at `FakeClaude`, with the Gemini keys unset: **no test reaches a paid API**;
- `GRADLE_USER_HOME` stays the real `~/.gradle` (a scratch one would download Gradle and every library again) and `ANDROID_HOME` the real SDK;
- `QTEST_FUNCTION_TIMEOUT=180000`, so a hung test fails after 3 minutes instead of hanging the run.

Projects come from `TestSupport::makeProject(files, git)` in temporary folders (`git init` and a first commit with a test identity when asked; the chat needs a git repository). `openWindow(root)` opens a `MainWindow` on one, activates it (completion and suggested next lines need focus) and opens the chat; `closeWindow` closes it and answers its save questions with Discard. Its timers belong to that window, so a leftover one cannot click a button in the next test's dialog.

## Fakes

- **`FakeClaude`**: a `QTcpServer` speaking the Messages API. It streams SSE (`message_start`, the content blocks' start / delta / stop, `message_delta`, `message_stop`) or answers JSON when the request is not streamed. Replies come from a queue (`enqueue(text(...))`, `tool(name, input)`), a handler or an interceptor that sees each request first (for the side requests: explore helpers, reranking). It records every request (`requests()`, `lastUserText`), assigns tool_use ids and can delay or fail with a status.
- **`FakeMcpHttp`**: an MCP server over Streamable HTTP (session id, JSON or event-stream answers, the GET notification stream, DELETE, 404 for a forgotten session, 400 without one) or the older HTTP + SSE (POST answered 405, `GET /sse` sends the `endpoint` event, messages posted to it). `requireAuth` wants `Bearer secret-token`. Its `slow` tool answers from a timer, so a cancel can arrive meanwhile.

## Reaching into the chat

`QodeTest` (in `TestSupport`) is a friend of `agent::AgentPanel` (forward-declared in `AgentPanel.h`) and wraps what the tests need: send, wait for idle, the mode, the queue, messages and their roles, approvals, grants, the journal (undo, redo, reject one file), editing an earlier message, Restore, plans, chat sessions and the MCP manager.

Approval cards wait in a nested event loop, so a test cannot answer one after `send` returns: `answerApprovalWhenAsked(chat, allow)` and the helpers next to it start a timer that answers the card when it shows and stops itself when the run ends. They return the `QTimer*`; a test that leaves early deletes it. A timer must never capture a stack variable of a test that has already returned (that was a stack smash on the device suite).

## Suites

| Suite | Covers |
| --- | --- |
| `TestSmoke` | a window opens on a project; the chat answers through FakeClaude |
| `TestChatEdits` | where the chat's edits land (a closed file saved without a tab and recorded in local history; CRLF, BOM and non-breaking spaces kept; an open tab edited as an unsaved, undoable change), undo / redo on disk around the user's own later changes, rejecting one file and the model being told, editing an earlier message, Restore and Redo, `move_path` with its import fixes, Plan and Ask modes, approvals (deny, allow once, Stop during a card), the queue, the typing guard |
| `TestChatFeatures` | git tools without asking and diffs masked, command grants and their prefixes, `@git` / `@problems` expanded and frozen, the turn digest and the stable request prefix, CLAUDE.md / AGENTS.md / rules in the system prompt, the explore helper (read-only, fresh history, two side by side), Apply Plan with `plan_progress`, another chat viewed while a run goes on, `run_tests` with pytest feeding Problems |
| `TestGhostText` | suggested next lines: the request, when none is sent (comment, string, mid-line, secret file, off), Tab as one undo step / Ctrl+Right / Escape / typing through, a call's `)` replaced, a late answer ignored, what drops one (caret moves, an extra caret, a chat edit, undo, the completion list taking Tab), a rejected key reported |
| `TestInlineEdit` | the request's related code, Accept as one undo step, Reject, a secret file never sent, closing the window with a proposal showing, suggested next lines staying out of the box's way |
| `TestSelection` | the editor's selection: easing from the anchor and settling, line breaks covered, a cleared selection fading (not after typing over it), syntax colours inside it and rounded corners (read from a grab of the viewport), extra carets' selections painted; in the chat input: easing and fading, wrapped lines, the placeholder still drawn |
| `TestWelcome` | the welcome page: project kinds from build files, "time ago", the branch from `.git/HEAD` (worktree file too), counting `git status --porcelain`, `MachineTools` version and adb device parsing, the Resume and recent cards opening their projects (a missing folder left out) |
| `TestLsp` | library navigation without a server: a JDK class's `jrt:` location opened from the JDK's `src.zip` (nested classes too), from another JDK of the same major version, the message when no JDK has sources (Ubuntu's package named); the declaration found in the opened Java / Kotlin file (Kotlin property names to Java getters, doc comments skipped); Kotlin server indexes found through fake server logs, the same hash in the old and new folder listed twice, and the prune rules (project gone, 60 days unused, moved into QODE's cache, never the open project) |
| `TestMeaningSearch` | keyword ranking with related words and declared names first, Claude reranking (order and cache, an empty answer keeping the keyword order, a rejected key stopping it, the pause after a failure), quick searches never asking, unsaved text searched, the chat's `semantic_search` labelled as reranked |
| `TestMcp` | Streamable HTTP (JSON and SSE answers, session and protocol headers, DELETE, a forgotten session, `${VAR}` headers and a 401, `tools/list_changed`, cancelling), the HTTP + SSE fallback, a chat calling an MCP tool (untrusted asks, trusted does not); and real servers when installed: `~/.local/bin/solidcraft-cli` (headless) and `blender-mcp` through `~/.local/bin/uvx` without Blender running (an error, no hang). Those two are skipped when missing |
| `TestAndroidPure` | no device or Gradle: Translate Missing's prompt, placeholder check and plurals; the Gradle Build Doctor's findings and edits; launch extras, validation and shell quoting; `am` output; AVD details and config |
| `TestAndroidDevice` | **only with `QODE_SUITE=Android`**, and skipped without adb or a device (`QODE_ANDROID_SERIAL` picks one): the Android App (Compose) template in a temporary folder built with Gradle, installed and started through the chat's `android` tools, a screenshot, a deep link, a refused unexported activity, a crash read back from Logcat, `missing_translations`, `gradle_doctor`, stop; the app is uninstalled afterwards. About a minute with a warm Gradle cache. At the end it stops the Gradle / Kotlin daemons it started: only `java` processes (by the program, not a command line that mentions Gradle, such as a shell), absent before the build and younger than the suite, and none at all when it skipped. An earlier version recorded the "before" list after the skip checks and matched command lines, so a run without a device killed the user's own daemon and the shell that started the tests |

## Writing a test

- Add the class to `tests/Suites.h`, the `run(...)` line to `tests/main.cpp` and the file to `SOURCES` in `tests/tests.pro` (no globbing, as in QODE.pro).
- Never call a real model: queue FakeClaude's answers, and check what QODE sent through `requests()`.
- Wait with `waitFor(predicate, ms)`, not fixed sleeps; `settle(ms)` only to let queued events run.
- Anything that needs the user's machine (a device, an installed tool) skips with `QSKIP` and a reason when it is missing.
- Leave no processes behind: stop servers, Gradle daemons and emulators a test started.

## Linux and Windows

Written and run on Linux. `tests.pro` links `build/.obj/*.o`; an MSVC build keeps its objects elsewhere (`release/*.obj`) and `test.sh` is a bash script, so running the suites on Windows needs a `tests.pro` scope for those objects and a `.bat` runner. Not tried on Windows.
