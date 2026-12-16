# TODO — qode-dev-ff

Working list for branch `qode-dev-ff`, built from the audit of 12 Dec 2026 (`plans/latest-audit-121226.md`, 40 items).
Every claim in the audit was checked against the code on `833cd82`. Where the audit is wrong or out of date, the item says so.

Workflow: one commit per item (or per sub-step where marked), dev-docs updated in the same commit, `scripts/compile.sh` clean,
Qt 6.4 checked with `QODE_QMAKE=/usr/bin/qmake6 scripts/compile.sh` for anything touching new Qt API. The user tests, then
`qode-dev-ff` is merged into `main` and development continues here.

Legend per item: **Audit** = the audit's own label (Improve/New, Micro/Medium/Big). **Verdict** = what the check found.
**Now** = what the code does today. **Do** = the work. **Watch** = constraints and risks. **Test** = how to check it.

---

## 0. Findings that change the audit

| # | Audit says | Code says | Effect |
|---|---|---|---|
| 5 | "Embed through the provider that has a key" | The Anthropic API has **no embeddings endpoint**. A Claude-only key cannot embed. A local model would be a third-party dependency (the project has none). | Item reworked: better local ranking without vectors. See #5. |
| 16 | preview_click / type / eval "ask every time" | They are `Risk::Dangerous`, and **"Allow for this chat" already covers each tool** for the chat (`AgentPanel::m_alwaysAllow`, cleared on new chat / load / project change). The approval dialog already names the element by ref (`m_refLabels`). | Mostly done. What is left: one grant for the three tools together, plus the card from #2. |
| 30 | "The run continues while the user edits other files" (as if it does not today) | The run does **not** block the editor today. Only the chat input is read-only while busy (`setBusy` → `m_input->setReadOnly`). The real gaps are: a guard for the file the user is typing in, a notice when the run ends, and switching chats during a run. | Size goes from Big to Medium. |
| 40 | "The changelog … lives in whats-new/" | `whats-new/` is **git-ignored** (`.gitignore:30`) and is never shipped. The shipped text is `packaging/changelog`. | The source changes to `packaging/changelog`, bundled through the qrc. |
| 12 | The header says only "Thinking… · 12s" | `AgentRun` already emits `"Running %1…"` with `m_tools->label(name)`, but for built-in tools that label is the **raw tool name** (`read_file`), not the call text ("Read src/a.cpp"). | Micro: pass `describe(name, args)` instead. |
| 9 | "Hold that turn's journal ops until the user accepts" | Holding edits back would break the in-run checks: diagnostics after edit and the dev-server check both read the edited buffers or files. `Journal::undo(Scope{turn, path})` already reverts one file of one turn. | Reworked: Keep / Reject per file **after** the turn, through the existing scoped undo. See #9. |
| 3 | Route move_path through the explorer's import update | Correct. `refactor/MoveRefactor` is pure Qt Core and thread-safe, so the chat can call it directly. | Valid as written. |
| 23/24 | Separate native and Python debuggers | Both would be cheapest as **one DAP client**: gdb ≥ 14 (`-i dap`), `lldb-dap`, `debugpy` and js-debug all speak DAP. | One shared foundation item (D0) before #23 and #24. |

### Overlapping items to build together

- **#10 + #28**: the command allowlist and its editor are one feature (policy, then UI).
- **#20 + #27**: rewind-and-edit and the checkpoint scrubber both sit on `Journal::undo(Scope{turn})`.
- **#5 + #17**: the code index (ranking, scope, pause).
- **#2 + #16**: the inline approval card is the base for the single preview grant.
- **#8 + #18**: both build "evidence blocks" (`MainWindowFix` excerpts, quote + files).
- **#21 + #29**: plan mode and the read-only sub-task share a "read-only tool set" switch in `AgentTools`.
- **#15 + #33 + #34**: the Android crash context (screenshot, resumed activity, recent log, last good run).
- **D0 → #23, #24, #14**: the debugger abstraction.

### Suggested order (phases)

1. **Quick wins (Micro)**: #12, #7, #19, #16 (after #2), #39, #40, #17.
2. **Chat feel (Medium)**: #2, #10+#28, #9, #3, #18, #8, #22, #20+#27, #6, #25, #4, #13.
3. **Memory and modes (Big)**: #1, #21, #29, #30.
4. **Debuggers**: D0, then #23, #24, #14.
5. **Android**: #15, #33, #34, #31, #36, #35, #37, #38, then #32.
6. **Network / optional**: #11, #5, #26.

### Rules every item must keep (from CLAUDE.md)

- User-visible text says **QODE**, never "agent" or "AI" (the Claude Code view is the exception).
- No hard-coded colours (new fields go in `Theme`). Panels in the right-hand island use `ElidedLabel` / `WrapLabel`.
- Nothing is written in the project folder. Per-project data goes through `SettingsManager` / `AppPaths`.
- Secrets never reach a model: `AiEnv::isSensitive` files are refused, and anything from terminals, logs or HTTP goes through `maskSecrets`.
- **Cache prefix**: the tool declarations and system prompt stay constant within a chat, and `Message::sent` is replayed verbatim. Any new per-turn context must be frozen into the message when it is sent.
- **Claude history is append-only within a run.**
- Qt 6.4 API only. Windows goes through `src/platform/`. Every new file goes into `QODE.pro` by hand, and resources go into `resources/qode.qrc`.

---

## Part A — Improvements (1–18)

### 1. Replay a bounded tool trace across turns — ✅ DONE (option A: every turn keeps its digest; a chat budget of 60k characters until /compact; rejected files (#9 step 5) are not in the digest, which is frozen before the user reviews)
**Audit:** Improve, Big. **Verdict:** Valid. This is the single biggest quality lever in the list.

**Now:** `Session::history()` (`src/agent/AgentSession.cpp:212`) replays the user's `sent` text, the final answer (`Message::answer()`) and a one-line `(actions)` list (`Message::actions()`). Tool results and the files read are gone on the next turn, so the model re-reads the same files and re-runs the same searches.

**Do:**
1. Add `QString Message::digest` (assistant), built **once** when the turn finishes and saved with the chat. It must never be rebuilt, because that would change the cached prefix.
2. Build it from the turn's `Block`s (`AgentPanel`, at run end):
   - files read: path + line ranges (no content), and for small reads (≤ ~60 lines) the first lines of the last read, clipped;
   - searches: query → top N `path:line` hits;
   - edits: path + changed line ranges + `+a/-r`;
   - commands: command, exit code, last ~10 lines of output through `maskSecrets`;
   - problems / diagnostics: counts + first 5 errors;
   - IDE / preview / android actions: the one-line summary each already has (`ToolResult::summary`).
3. Budget: ~1.5–3k characters per turn, and only the **last K turns** (e.g. 3) get a digest in `history()`; older turns keep the one-line actions. Because only the newest turns carry the digest, the prefix shifts when K slides. To keep caching, freeze the decision: the digest stays in the replay of the turn that had it until `/compact`.
   - Option A (cache-friendly): every turn keeps its digest forever, with a hard character cap, and `/compact` trims.
   - Option B: a sliding window costs one cache miss per turn.
   - Prefer **A**. Measure with `QODE_AGENT_DUMP_TOOLS`-style stderr dumps of the replay size.
4. Replay the digest as **plain text** inside the model turn (`[What I did in this turn]` block after the answer), **not** as structured `tool_use` / `functionCall` parts. Replaying Claude `tool_use` blocks across turns needs matching `tool_result` blocks and interacts with thinking blocks. Text avoids all of that, and the in-run append-only rule is untouched.
5. `/compact` already restarts from the summary. Make the summary prompt include the digests so they are condensed rather than lost.
6. Secrets: digests come only from data that already went to the model in that run, and pass through `maskSecrets` again.

**Watch:** context growth (a long chat with 30 turns × 3k = 90k characters). Add a per-chat total cap, beyond which the oldest digests fall back to `actions()`. That change is made once, at compaction, not every turn.

**Test:** ask "what does X do", then "now change it". The second run must not call `read_file` on the same file. Check the request log and `cachedTokens` stay high across turns, with Gemini and Claude.

**Files:** `agent/AgentSession.{h,cpp}`, `agent/AgentPanel.cpp` (build at finish), `dev-docs/agent.md`.

---

### 2. Permission cards, and stop asking for read-only git — ✅ DONE
**Audit:** Improve, Medium. **Verdict:** Valid. Both halves are confirmed.

**Now:**
- `addGit` (`AgentTools.cpp:1761`) makes **every** git tool `Risk::Dangerous`, including `git_status`, `git_diff` and `git_log`.
- `AgentPanel::approve` (`AgentPanel.cpp:1779`) is a modal `QMessageBox` with Allow once / Allow for this chat / Deny.
- The Claude Code view has inline permission cards (`claudecode/ClaudeCodeSession`, `ClaudeCodePanel`).

**Do:**
1. Split `addGit` into read-only (`status`, `diff`, `log` → `Risk::ReadOnly`, no approval) and writing (`add`, `unstage`, `commit`, `switch`, `stash` → stay Dangerous). The diff output passes through `maskSecrets`, since a diff can contain a key the user is about to commit.
2. Replace the `QMessageBox` with an **inline card** in the live turn (`AgentTurnView`), styled like the Claude Code card (reuse its widget if it can be lifted into a shared place, for example `ai/` or `window/`):
   - title (the call text), detail (command and working folder, native separators; for preview, the element; for http, the request as written);
   - buttons: Allow once, Allow for this chat, Deny, plus Deny with a note (optional; the note goes back in the tool error so the model can adapt);
   - keyboard: Enter = Allow once, Esc = Deny, focus moves to the card.
3. `approve` is called synchronously from `AgentTools::execute` on the UI thread. Keep that contract with a local `QEventLoop` that waits for the card's answer (the same pattern `run_command` and MCP calls already use). Stop must end the loop with Deny.
4. After the answer, the card collapses into a one-line row ("Allowed: git commit -m …" / "Denied").
5. A desktop notice / `QApplication::alert` when approval is waiting and the window is not active (reuses `app/DesktopNotify`; pairs with #30).

**Watch:** the system prompt / tool description text mentions approval. Update the git tool descriptions (and keep them constant afterwards for caching). UI text says QODE.

**Test:** git_status runs without a card; git_commit shows a card; Allow for this chat covers the next commit; Stop while a card waits → the run stops cleanly. Check both providers.

**Files:** `agent/AgentTools.cpp`, `agent/AgentPanel.cpp`, `agent/AgentTurnView.{h,cpp}`, possibly a shared `ApprovalCard`, `dev-docs/agent.md`.

**Done:** the card lives in `agent/AgentPanelApproval.cpp` (own small widget, styled with the Claude Code card's object names; the Claude Code card itself is tied to the CLI's permission JSON, so it was not lifted). Differences from the plan: the card is removed after the answer instead of collapsing into a row, because the tool's row in the turn already shows "denied" or the result; Deny with a note is the note field plus Deny (no separate button). Tested with Gemini only.

---

### 3. Chat renames fix imports — ✅ DONE
**Audit:** Improve, Medium. **Verdict:** Valid.

**Now:** `move_path`'s description says "References (imports, includes) are NOT updated: fix them yourself". The explorer's drag-and-drop goes through `refactor/MoveController` → `MoveRefactor::plan` (JS/TS, CSS, Python, JVM, C/C++/qmake/CMake, QML, Go, Rust passes; pure Qt Core, thread-safe).

**Do:**
1. In `AgentTools::movePath` (non-copy), after the confinement checks:
   - build the `MoveRefactor::Input` (the project files from `ProjectFiles`; open buffers as overrides through `FileAccess`);
   - call `plan()` synchronously. It is fast enough for a single move; a worker thread plus a local event loop is the fallback for big projects.
2. Do the move, then apply each file's `TextEdit`s through the same journal path as `edit_range` (`applyOne` / `record`), so undo of the turn reverts the move **and** the import edits in the right order, and every touched file shows as a change card.
3. The answer lists `references_updated: [{path, edits}]`, and the description becomes "References are updated (imports, includes, packages…); check the listed files."
4. Respect `WatchGuard::Scope` for folder moves (already in `MoveController`; reuse the same helper).
5. A Kotlin/Java package rename moves the folder and updates `package` lines. Make sure the journal records the Move op before the Text ops so undo restores them correctly.

**Watch:** overlapping edits are dropped by `Ctx` (already handled). Diagnostics after edit will run on all touched files (good, but it can be slow on big refactors; cap at ~20 files and list the rest).

**Test:** move a TS component used in 3 files, move a Kotlin class to another package, rename a C++ header. Undo once restores everything.

**Files:** `agent/AgentTools.cpp`, maybe a small adapter in `refactor/`, `dev-docs/agent.md`, `dev-docs/refactor.md`.

**Done:** `AgentTools::referencePlan` / `applyReferenceChange`. Differences: the edited files show in the answer (`references_updated`) and the turn's footer, not as separate change cards (one tool call has one card); the diagnostics cap was not needed for the test. Tried live only with TypeScript (3 importers, one Undo restored all); Kotlin packages and C++ includes are the explorer's tested passes.

---

### 4. Inline edit sees the neighbourhood — ✅ DONE
**Audit:** Improve, Medium. **Verdict:** Valid.

**Now:** `ai/InlineEdit` + `ai/InlineClient`: one streamed request, no tools, the whole file (or a window around the marked lines above `kMaxFileChars = 160000`, `InlineEdit.cpp:34`). There are no diagnostics and no related code.

**Do:**
1. Diagnostics: take `LspManager` diagnostics that intersect the marked lines ± 3, plus the file's errors (capped at 10), and add a `<diagnostics>` block to the request.
2. Related code: call `CodeIndex::search` with the marked text + the instruction as the query. Keyword ranking is always local, so this sends nothing extra unless embeddings are on and a key exists, which is the user's existing setting. Add 2–3 top sections from **other** files, ≤ 4 KB total, as `<related>`.
3. Definitions (optional, better than search): ask the LSP for the definition of identifiers in the selection (at most 5) and add their signatures. Cheap and precise for C++/Kotlin.
4. Keep Accept/Reject as one undo step (already the case; verify after the prompt change).
5. No tools and no shell: unchanged.

**Watch:** latency. Inline must stay fast, so give the context gathering a 300–500 ms budget and skip what is not ready. Secret files are never included (`AiEnv::isSensitive`).

**Test:** select a call with a type error and ask "fix" → the model uses the diagnostic. Ask "use the helper from utils" → it finds it.

**Files:** `ai/InlineEdit.cpp`, `ai/InlineClient.cpp`, `window/MainWindowInline.cpp` (access to LSP + index), `dev-docs/editor.md`.

---

### 5. Meaning search with whichever key the user has — ✅ DONE
**Audit:** Improve, Medium. **Verdict:** **Needs rework** (see section 0).

**Now:** `CodeIndex` ranks with BM25 (local, always on), plus Gemini `gemini-embedding-2` cosine when `ai/codeEmbeddings` is on and a **Gemini** key exists, merged by RRF. A Claude-only user gets keywords only, and the note says so.

**Why the audit's fix does not work:** the Anthropic API has no embeddings endpoint (Anthropic points to a separate vendor). A "local index that never leaves the machine" needs an embedding model plus a runtime (ONNX / ggml), which breaks "no third-party dependencies" and adds ~100 MB.

**Do instead:**
1. **Better local ranking** (benefits everyone, no key):
   - symbol-aware boosts from LSP `workspace/symbol` when a server is up (a query matching a declared name ranks its section first);
   - path/term proximity and a bigram index for multi-word queries;
   - synonyms from identifiers split by camelCase (already split), plus a small hand list (auth ↔ login, delete ↔ remove…).
2. **Claude rerank (opt-in, off by default)**: for a Claude-only user, BM25 top 30 → one cheap Haiku request with the section titles + first lines → it returns an ordering. This costs tokens per search, so it sits behind the same header switch ("Search by meaning", renamed to say which provider), with a tooltip that explains the cost.
3. Make the header menu honest: "Meaning search: Gemini embeddings / Claude reranking / off (keywords only, nothing leaves the computer)".

**Watch:** never send secret files (already filtered by `indexableName`). Rerank requests go through `maskSecrets`.

**Test:** with a Claude-only key, semantic_search "where is the login handled" finds the auth file. With the switch off, no network request is made (check with `ANTHROPIC_BASE_URL` pointing at a dead port).

**Files:** `agent/CodeIndex.{h,cpp}`, `agent/AgentPanel.cpp` (menu), `dev-docs/agent.md`.

**Done (December 2026):** related words (weighted 0.4), declared-name boost and proximity boost in the keyword ranking; Claude reranking with Haiku as a third mode; the header menu offers Gemini Embeddings / Claude Reranking / Off. Symbol boosts use the index's own declared names instead of LSP `workspace/symbol` (same effect, no server needed). Tested against a local stand-in for the Messages API, not yet with a real Claude key.

---

### 6. Project instructions that can be updated — ✅ DONE
**Audit:** Improve, Medium. **Verdict:** Valid.

**Now:** `/init` writes AGENTS.md through a normal run and **refuses when it exists**. `AgentRun::systemPrompt` appends AGENTS.md. There is no QODE-side per-project rules file.

**Do:**
1. `/init` when AGENTS.md exists → an **update** run: the prompt tells the model to read the existing file, re-check each section against the tree (build commands, folders, test commands), keep sections it cannot verify and the user's own prose unchanged, and edit with `replace_text` (journaled, undoable; a diff card shows what changed). Offer `/init --fresh` to rewrite.
2. **QODE project rules** (not in the repo): `<project data dir>/rules.md` (via `AppPaths` / project data dir), edited from the chat header menu ("Project rules…") in a small editor dialog. Appended to the system prompt after AGENTS.md, capped (e.g. 4 KB, with a warning when over).
3. Note for caching: rules are part of the system prompt, so a change means one cache miss. Read the rules **once per chat** (freeze them with the chat, like `toolGroups`), or accept the miss and say so in the dialog ("applies from the next message").
4. Optionally also read `CLAUDE.md` when there is no AGENTS.md (many repos have only that).

**Watch:** nothing is written into the project except AGENTS.md, which the user explicitly asked for with /init (unchanged behaviour).

**Test:** /init on a repo with AGENTS.md → small diff, not a rewrite. Rules text visible in a `QODE_AGENT_DUMP`-style dump of the system prompt.

**Files:** `agent/AgentPanel.cpp` (runSlash), `agent/AgentRun.cpp` (systemPrompt), a new `dialogs/ProjectRulesDialog` (or reuse a simple text dialog), `dev-docs/agent.md`.

---

### 7. A context meter on the QODE chat — ✅ DONE
**Audit:** Improve, Micro. **Verdict:** Valid. The widget exists.

**Now:** `claudecode::ContextMeter` (a ring, accent → warning → error, click compacts) is used only in the Claude Code view. The QODE chat has the usage button (tokens and cost after the fact) and `Message::contextTokens`.

**Do:**
1. Put a `ContextMeter` in the QODE chat input row (next to the model picker). `used` = the last request's input tokens (`m_live.contextTokens`, else the last assistant message's `contextTokens`), and `window` = the model's context window (add `contextWindow` to `AiModels`, which also feeds #1's caps).
2. Click = `/compact` (with the same confirmation the Claude Code view uses, if any).
3. ~~Above ~85 %, the notice row suggests /compact once per chat.~~ Not done: the notice row disables the input (it is for blocking problems). The ring turns warning / danger colour instead, and its tooltip says click to compact.
4. Before Send, add an estimate of the draft (characters / 4) so the ring shows "after this message".

**Watch:** (kept in `claudecode::` for now and included from the chat.) The namespace is `claudecode::`. Either move the class to a shared place (`ai/` or `window/`) in the same commit, or include it as is. Moving it is cleaner, and claude-code.md and agent.md both need updating.

**Test:** a long chat fills the ring; click → summary; the ring resets with the "compacted" tooltip.

**Files:** `claudecode/ContextMeter.*` (maybe moved), `agent/AgentPanel.cpp`, `ai/AiModels.h`, dev-docs.

---

### 8. Fix with QODE on the remaining failure surfaces — ✅ DONE
**Audit:** Improve, Medium. **Verdict:** Valid. Four new entry points.

**Now:** `window/MainWindowFix.cpp` has `fixFailedCommand`, `fixProblems`, `fixAndroidCrash` and `fixPreviewError`, all through `startFixChat(display, intro, quote, quoteLead, files)` with `fixExcerpt` / `fixLocations`.

**Do (one commit each):**
1. **Paused debugger exception** — ✅ DONE (`DebugPanel` shows `m_exception` when `reason == "exception"`): a "Fix with QODE" button on the exception banner. Quote = the exception class/message + the top 15 frames (project frames resolved to files, like `debug_state`), plus the frame's variables (names and short values, masked). Files = the project frames' files, with excerpts around the lines. The request says the session is paused and the `jvm_debug` tools are available to inspect more.
2. **Failed .http request** — ✅ DONE (`HttpPanel::requestFinished` with 4xx/5xx or a network error): the button in the response view. Quote = method, URL **as written** (variables unexpanded, no environment secrets), status, masked headers, body clipped to 4 KB. Files = the `.http` file + server route files when Spring/Ktor route lookup knows the handler (Ktor's routes panel, Spring mappings).
3. **Gradle build failure** — ✅ DONE in `gradle/GradleBuildView` (QODE's own build view, not the terminal, so the terminal's button does not cover it): quote = the failed task + the "What went wrong" block + compile errors (`path:line: message`). Files = from those errors via `fixLocations` (Kotlin `e: file:///…:12:5` form included).
4. **Merge conflict** — ✅ DONE (`git/GitPanel` conflicted files): "Resolve with QODE": quote = the conflict hunks (ours/theirs/base, at most N), the branch names and the merge/rebase state. The request says to keep both intents and not to run `git` writes without asking. After the edits, the user marks the file resolved (or the model calls `git_add` with approval).

**Watch:** every quote through `maskSecrets`. Secret files never attached. Keep the user bubble's short line style ("Fix this: …").

**Test:** one live run per surface with a small project (JUnit exception, a 500 from httpdemo, a Gradle compile error, a two-branch conflict).

**Files:** `window/MainWindowFix.cpp`, `debug/DebugPanel`, `http/*`, `gradle/GradleBuildView`, `git/GitPanel`, `dev-docs/agent.md` + the area docs.

---

### 9. Keep or reject a turn's edits per file — ✅ DONE
**Audit:** Improve, Medium. **Verdict:** Reworked (see section 0). Do not hold edits back.

**Now:** `AiChangeCard` shows a fold-out diff and has `openRequested`. The turn footer has Undo / Redo for the whole turn. `Journal::undo(Scope{turn, path, startLine, endLine})` can already revert one file, or even one hunk.

**Do:**
1. On each change card (finished turns only): **Reject** (= `Journal::undo({turn, path})`) and **Keep** (= dismiss/collapse; purely visual, stored in the chat so it survives reload).
2. Per-hunk reject inside the expanded diff (gutter button per hunk → `Scope` with a line range). The journal already supports it.
3. A conflict (the user edited the file since) shows the existing conflict message with a "Revert anyway" (force) choice.
4. The turn footer gains "Review changes" (expands every card) next to Undo / Redo.
5. Tell the model in the next turn: rejected files go into the digest from #1 ("user rejected edits to x.cpp"), so it does not redo them.

**Watch:** a card whose changes were rejected must redraw as "Rejected". Redo restores it. Keep the state consistent with `list_changes`.

**Test:** a turn edits 3 files; reject one → the file reverts and the others stay; redo brings it back; reload the chat → the states persist.

**Files:** `ai/AiChangeCard.{h,cpp}`, `agent/AgentTurnView.cpp`, `agent/AgentPanel.cpp`, `agent/AgentSession` (state), `dev-docs/agent.md`.

**Done:** Reject / Restore per file on each card, Review Changes in the footer, Revert Anyway on a conflict, the note to the model in the next message. Differences: no Keep button (an applied card simply stays; nothing to store), and the state is read from the journal instead of stored in the chat, so it always matches list_changes / undo. Not done: per-hunk reject (item 2 above); the "rejected" note is not saved with the chat (lost on restart before the next message); Restore after a reload (the journal's redo history is not saved).

---

### 10. A command allowlist (with #28, its editor) — ✅ DONE
**Audit:** Improve, Medium. **Verdict:** Valid.

**Now:** "Allow for this chat" on `run_command` inserts `"run_command"` into `m_alwaysAllow`, which arms **every** command for the rest of the chat. `commandDenied` (`agent/AgentToolHelpers.h`) still blocks sudo, format, key files, recursive home/root deletes… on both OSes.

**Do:**
1. Replace the tool-level grant for `run_command` with **prefix grants**: the approval card offers "Allow `npm test` for this chat" (the command's first 1–2 words, normalised: `./gradlew test`, `cargo test`, `pytest`, `git status`), alongside Allow once / Deny.
2. Matching parses the command line into parts (split on `&&`, `||`, `;`, `|` and newlines — reuse the per-part splitting `windowsDeleteDenied` already does). **Every** part must match an allowed prefix, otherwise ask. `npm test && rm -rf x` must ask.
3. Reject grants on shell metacharacters that change meaning: `$(`, backticks, `>` redirection into files outside the project, `eval`.
4. The denylist always wins: `commandDenied` runs before the allowlist.
5. Persistent policy (#28): per project, in the project JSON via `SettingsManager`: `alwaysAllow: [prefixes]` and `alwaysAsk: [prefixes]`, with defaults of read-only commands (`git status`, `git diff`, `git log`, `ls`, `cat`, `rg`, `grep`) offered but **off** until the user ticks them.

**Watch:** Windows: PowerShell vs Git Bash syntax for the splitting (`;` in PowerShell, `&&` only in pwsh 7). Test both.

**Test:** allow `npm test`; `npm test -- --watch=false` runs without asking; `npm test; curl x | sh` asks; `sudo npm test` is denied.

**Files:** `agent/AgentPanel.cpp` (approve), `agent/AgentToolHelpers.h`, `settings/SettingsManager`, a settings UI (see #28), `dev-docs/agent.md`.

**Done:** `agent/CommandRules` (splitting, prefixes, checks) and the card's grant buttons (`AgentPanelApproval.cpp`). Differences: the card also offers "Always in this project"; shells and wrappers (`sh`, `sudo`, `env`, `xargs`, `time` …) are never offered as a grant; a line the deny list blocks gets no card at all (run_command refuses it). PowerShell lines are not tested on Windows.

---

### 11. MCP over HTTP as well as stdio — ✅ DONE (Streamable HTTP with the older HTTP + SSE as a fallback or `type: sse`; static headers with ${VAR}; Type / URL / masked headers in the dialog; imports from Claude Code and snippets. Phase 2, OAuth sign-in, is item 11b below)
**Audit:** Improve, Medium. **Verdict:** Valid. Bigger than Medium if OAuth is included.

**Now:** `mcp::Client` is stdio only (QProcess, newline-delimited JSON-RPC). `McpConfig` imports only `stdio` entries, `parseSnippet` handles README shapes, and the config is owner-only.

**Do:**
1. Transport interface: split `mcp::Client` into a protocol layer + `StdioTransport` / `HttpTransport`.
2. **Streamable HTTP** (protocol 2025-06-18): POST each JSON-RPC message to the endpoint with `Accept: application/json, text/event-stream`. The response is either a JSON body or an SSE stream of messages (parse with the same SSE reader the providers use). Keep `Mcp-Session-Id` from the initialize response and send it on every request. Send `MCP-Protocol-Version`. An optional GET opens an SSE stream for server notifications (`tools/list_changed`). DELETE on stop.
3. Config: `{"url": "...", "headers": {"Authorization": "Bearer ${TOKEN}"}}` with `type: "http"` (Claude Code's shape) and `${VAR}` expansion. Import HTTP entries from `~/.claude.json` / `.mcp.json` / snippets.
4. Auth, phase 1: static headers only (most "paste a token" servers). Phase 2 (separate item): OAuth 2.1 with PKCE and dynamic client registration (a browser round-trip and a localhost redirect listener; tokens stored owner-only). Flag phase 2 as its own TODO.
5. Keep the approval rule and the tool naming (`mcp__server__tool`), and keep declarations stable within a chat (`prepareMcpTools` before each run: unchanged).
6. The McpDialog form gets a Type selector (Command / URL), and a URL row with a headers editor (KEY: value lines; values hidden).
7. Never log header values (the dialog's Log shows request lines without secrets).

**Watch:** proxies and broken IPv6 (the reference memory says IPv6 is broken on this machine; the app already has a fix for network requests hanging on IPv6, so reuse that NAM setup). Timeouts and cancellation map to `notifications/cancelled` as on stdio.

**Test:** a local test server (a small Python Streamable HTTP server in the scratchpad), then one real hosted server with a token.

**Files:** `mcp/McpClient.*` (split), new `mcp/McpHttp.*`, `mcp/McpConfig.*`, `mcp/McpDialog.*`, `QODE.pro`, `dev-docs/agent.md`.

---

### 12. The header names the current action — ✅ DONE
**Audit:** Improve, Micro. **Verdict:** Partly there.

**Now:** `AgentRun.cpp:508` emits `"Running %1…"` with `m_tools->label(name)`, which is the MCP label or the **raw tool name** for built-in tools. Other statuses: "Checking a.cpp for errors…", "Checking the dev server…", "Writing…", retries. Check whether `AgentRunClaude` takes the same path for tools.

**Do:**
1. Use `m_tools->describe(name, args)` (the call text: "Read src/MainWindow.cpp", "Run `./gradlew test`") for the status, shortened and elided in the header.
2. Waits name what they wait on: server starts ("Waiting for the web server…"), android_run ("Building app…" / "Installing…" from `m_androidAgent` state), approval ("Waiting for your approval").
3. The elapsed timer stays.

**Test:** a run with read, command and server_start shows each label in turn, with both providers.

**Files:** `agent/AgentRun.cpp`, `agent/AgentRunClaude.cpp`, tool wait helpers, `dev-docs/agent.md`.

---

### 13. Long transcripts stay cheap to scroll — ✅ DONE (steps 1, 2 and 4; placeholders, step 3, not built: opening a 100-turn chat still takes ~0.5 s)
**Audit:** Improve, Medium. **Verdict:** Valid.

**Now:** `AgentPanel::rebuild()` deletes and recreates **every** message widget (`AgentTurnView`, bubbles, footers) in a `QScrollArea`. Rebuild happens on new chat, load, run finished and compact. Diff cards (`AiDiffView`, a `QPlainTextEdit`) exist even when collapsed (check: `setExpanded`).

**Do:**
1. **Lazy diff cards:** create `AiDiffView` only on first expand, and destroy it on collapse after a delay. The collapsed card is a label + stats.
2. **Incremental rebuild:** when a run finishes, update the last turn in place instead of rebuilding everything (append-only in the common case).
3. **Placeholder turns:** turns more than ~N screens above the viewport become a fixed-height placeholder (the height measured when they were last laid out), materialised again when scrolled near. Markdown re-render is the expensive part.
4. Measure first: a chat with 100 turns, time `rebuild()` and a splitter drag, with the same method as the Claude Code "Long conversations" note.

**Watch:** copy buttons, `m_lastTurn`, `setCopyPinned` and search-in-chat (if any) must work with placeholders. The scroll position must not jump when a placeholder materialises (keep its measured height).

**Test:** load a 100-turn chat: open time and splitter drag before/after, in ms.

**Files:** `agent/AgentPanel.cpp`, `agent/AgentTurnView.*`, `ai/AiChangeCard.*`, `dev-docs/agent.md`.

---

### 14. Richer JVM debug tools ✅ DONE (conditions, hit counts, logpoints and exception breakpoints: the gutter's right-click menu, an Exception Breakpoints dialog, saved with the project; the chat's debug_breakpoints takes condition / hit_count / log / exception, debug_state returns log lines and recent evaluations; DAP adapters get the options natively)
**Audit:** Improve, Medium. **Verdict:** Valid. JDWP supports most of it natively.

**Now:** `debug_breakpoints` (add / remove / clear / list, line only), `debug_start`, `debug_state`, `debug_step`, `debug_evaluate`, `debug_stop`. The user's UI has no condition or hit count either (check `DebugWorker` event requests).

**Do:**
1. **Hit count:** the JDWP EventRequest `Count` modifier (modKind 1) on the breakpoint request.
2. **Condition:** JDWP has no condition modifier. On a stop, evaluate the condition (existing evaluate path); if false, resume silently and do not count it as a stop (`m_debugStops` must not move). Show the condition in the gutter tooltip.
3. **Exception breakpoints:** an EventRequest for `EXCEPTION` with the `ExceptionOnly` modifier (class ref or null, caught/uncaught flags). Tool: `debug_breakpoints action=exception class=java.lang.IllegalStateException caught=false`.
4. **Logpoints** (bonus): evaluate the message on stop, write it to the debug console, auto-resume. Cheap once 2 exists. Lets the model trace a loop without stepping.
5. `debug_state` returns the last few `debug_evaluate` results with their frame (a small ring buffer in the window side).
6. The user's UI gets the same: right-click breakpoint → Condition… / Hit count… / Log message…, plus an exception breakpoints dialog. Breakpoint data is saved with the project (extend the stored breakpoint struct; keep old files loading).

**Watch:** a condition evaluated in a hot loop is slow over JDWP (each eval is a round trip). Document it, and prefer hit counts where possible.

**Test:** an off-by-one loop: a condition `i == 9` stops once; an exception breakpoint catches a thrown ISE; a logpoint prints 10 lines and never stops.

**Files:** `debug/DebugWorker.*`, `debug/DebugSession.*`, `debug/DebugTypes.h`, `editor` gutter, `agent/AgentToolsDebug.cpp`, `window/MainWindowIdeDebug.cpp`, `dev-docs/jvm.md`, `dev-docs/agent.md`.

---

### 15. Close the Android run loop — ✅ DONE
**Audit:** Improve, Medium. **Verdict:** Valid (pairs with #33).

**Now:** `android_run` returns compile errors (≤ 25) or the recent warnings/errors (≤ 20) plus `crashed` (3 s wait via `LogcatView::crashedAfter`). The screenshot is a separate tool, and `show: true` opens the full image in the media panel.

**Do:**
1. On `crashed: true`, the answer also carries:
   - the crash trace (first 20 lines + every "Caused by"), already available from Logcat;
   - the **resumed activity** (`adb shell dumpsys activity activities` → `topResumedActivity` / `mResumedActivity`, with a fallback for older APIs);
   - a screenshot (the same 1000 px path as `android_screenshot`), sent as an image (the crash dialog or the launcher still says something).
2. On a successful start (no crash): optionally the resumed activity + one screenshot, when the request had `screenshot: true` (default off, to keep tokens low).
3. When the user asked to see the screen (the model passes `show: true`), the full-size PNG is saved and shown as today.

**Watch:** the screenshot costs a few hundred tokens. Only on crash or on request.

**Test:** a deliberate NPE in `onCreate` → the answer has trace, activity and picture in one call.

**Files:** `agent/AgentToolsAndroid.cpp`, `window/MainWindowIdeAndroid.cpp`, `android/Logcat*`, `dev-docs/android.md`.

---

### 16. One approval for a preview session — ✅ DONE
**Audit:** Improve, Micro. **Verdict:** **Mostly done already** (see section 0).

**Now:** "Allow for this chat" on preview_click covers preview_click for the chat (per tool). The dialog already names the element ("Type into textbox "Email" (e4)").

**Do (what is left):**
1. A grant group: "Allow page actions for this chat" covers `preview_click` + `preview_type` (not `preview_eval`, which runs arbitrary JS and keeps its own grant).
2. ~~The transcript row of an auto-allowed click shows the element label.~~ Already so: the call text is `Click button "Subscribe" (e4) in the page`.
3. Built on the card from #2 (no modal dialog).

**Test:** the first click asks; the grant covers typing; eval still asks; a new chat asks again.

**Files:** `agent/AgentPanel.cpp`, `agent/AgentToolsPreview.cpp`, `dev-docs/agent.md`.

---

### 17. Scope and pause for the code index — ✅ DONE
**Audit:** Improve, Micro. **Verdict:** Valid.

**Now:** the index covers the whole project, stops at 60k vectors (and at 40k files), adapts its batches to 429s, and the header menu shows state + Rebuild.

**Do:**
1. **Pause / resume embedding** in the header menu (BM25 splitting continues; only the network embedding stops). Remember the state per project.
2. **Scope:** "Embed only…" picks folders (stored per project). Sections outside the scope stay keyword-searchable.
3. A progress line in the menu: "Embedding 12,400 / 31,000 sections · paused / waiting 20 s after rate limit".
4. ~~Exclusions: honour `.gitignore` and a per-project exclude list.~~ Not done: the index takes the file index's list (`ProjectFiles`), which skips a fixed set of dependency / build / cache folders (node_modules, __pycache__, .cache …) but does not read `.gitignore`; `.gitignore` and an exclude list remain open.

**Test:** a big repo: pause → no section requests (a search still embeds its query); resume continues from the cache.

**Files:** `agent/CodeIndex.*`, `agent/AgentPanel.cpp`, `settings/SettingsManager`, `dev-docs/agent.md`.

---

### 18. Mentions for the things the tools already know — ✅ DONE
**Audit:** Improve, Micro. **Verdict:** Valid. Small if it reuses the Fix builders.

**Now:** `AiInput` `@` → file mentions (fuzzy over `m_files`, open files first).

**Do:**
1. Extra entries at the top of the mention popup: `@problems`, `@git` (status + diff stat), `@terminal` (last output of the shown pane, masked), `@selection` (the editor's selection with path:lines), `@preview` (url, errors, failed requests), `@logcat` (Android).
2. On send, expand each into a quoted block built by the same code Fix with QODE uses (`fixExcerpt`, `ideProblems`, `terminal_output`, `maskSecrets`), frozen into `Message::sent` (cache-safe).
3. The bubble shows chips ("@problems · 3 errors"), not the expanded text.

**Watch:** the expansion happens at send time and is frozen. Size caps per block (4 KB).

**Test:** "why does this fail @terminal" → the model answers without calling terminal_output.

**Files:** `ai/AiInput.*`, `agent/AgentPanel.cpp`, `window/MainWindowFix.cpp` (shared builders exposed through the IDE hook), `dev-docs/agent.md`.

**Done:** `agent/AgentPanelMentions.cpp`. Differences: the blocks come from the chat's own read-only tools (`AgentTools::execute`), not from the Fix builders; the bubble shows the text as typed, without chips. Only @terminal was tried live.

---

## Part B — New (19–40)

### 19. A prompt queue — ✅ DONE
**Audit:** New, Micro. **Verdict:** Valid.

**Now:** `setBusy(true)` makes the input read-only. Fix with QODE / Ask about this while busy already "wait in the input".

**Do:**
1. Keep the input editable while busy. Enter (Ctrl+Enter) while busy → append the draft to a **queue** shown as small rows under the input (text, remove ×, edit by click).
2. When the run finishes (not when it is stopped or fails), send the first queued item. Stop leaves the queue paused, with a "Send next" button.
3. Pictures and quotes travel with the queued item.
4. The Send button while busy stays Stop; a separate small "queue" hint shows Enter's new meaning. (Done as in the Claude Code view: the button stops only while the input is empty, and its tooltip says it queues otherwise.)

**Test:** queue two prompts during a run → they run in order; Stop pauses the queue.

**Files:** `agent/AgentPanel.cpp`, `ai/AiInput.*`, `dev-docs/agent.md`.

---

### 20. Edit a previous message and rewind (with #27) — ✅ DONE
**Audit:** New, Medium. **Verdict:** Valid. The journal makes it feasible.

**Do:**
1. A user bubble gets "Edit" (pencil, on hover). Editing opens the text in the input with a banner "Editing message 4 — later messages will be removed".
2. On send: `Journal::undo` for every turn ≥ that turn (newest first, `Scope{turn}`), with the conflict check. Files the user changed since are **left alone** and listed in a note.
3. Drop the messages from that point, append the edited message, run.
4. Redo is not offered across a rewind (make the journal's redo stack drop those turns).
5. Cache: the prefix up to the edited message is unchanged, so the cache still hits.

**Watch:** server / terminal side effects (commands that ran) cannot be undone. Say so in the banner ("Commands that ran are not undone").

**Test:** 3 turns editing files; edit turn 2 → turns 2–3 edits reverted, turn 1 kept, the new run starts.

**Files:** `agent/AgentPanel.cpp`, `agent/AgentJournal.*`, `agent/AgentSession.*`, `dev-docs/agent.md`.

---

### 21. Plan mode — ✅ DONE (option (a): all tools declared, non-read ones refused; step 4: Apply numbers the plan's steps, the model ticks them with plan_progress and the turn shows a checklist box)
**Audit:** New, Big. **Verdict:** Valid.

**Do:**
1. A mode switch in the input row: **Ask / Plan / Act** (default Act = today's behaviour), saved per chat.
2. In Plan: `AgentTools` declares only `Risk::ReadOnly` tools plus read IDE tools. **Problem:** changing the declared tools flips the cached prefix. Options:
   - (a) keep declaring all tools but refuse non-read ones with "plan mode: read only" (cache-safe; the model may still try them);
   - (b) declare a stable read-only set for plan chats only.
   Prefer **(a)**, plus a system-prompt line that is part of the **user message** (`sent`), not the system prompt, so the prefix holds.
3. The run ends with a plan block (a Markdown checklist: steps, files, risks, test). It renders as a plan card with **Apply** (switches to Act and sends "Apply the plan above", the plan text quoted) and **Edit** (the plan goes into the input for changes).
4. Optional: Apply runs steps one by one with a checkbox per step updated by the model (later).

**Test:** "plan: add dark mode toggle" → no edits, a plan card; Apply → a normal run that follows it.

**Files:** `agent/AgentPanel.cpp`, `agent/AgentTools.cpp` (mode gate), `agent/AgentTurnView.cpp` (plan card), `dev-docs/agent.md`.

---

### 22. A run_tests tool — ✅ DONE
**Audit:** New, Medium. **Verdict:** Valid.

**Do:**
1. `run_tests {path?, name?, scope: file|all|failed}` (core; `Risk::Dangerous`, since it runs project code; grants per #10).
2. Detection, reusing what the window knows:
   - JVM: Gradle `test --tests <class>` / Maven `-Dtest=`, as the ▶ lens does (`m_lastTestClass`, lens command builders);
   - Rust: `cargo test <name>` (rust-analyzer lens commands);
   - Python: `pytest path::name` (or unittest) in the active venv (`Platform::venvProgram`);
   - JS/TS: the package.json `test` script via the detected manager (vitest/jest name filter when known);
   - C/C++: `ctest` when a CMake build dir exists, else ask.
3. Runs headless (like `run_command`, same timeout/cancel/masking). Parse the results:
   - JUnit XML (`build/test-results`, `target/surefire-reports`);
   - pytest `--junitxml` to a temp file in QODE's cache;
   - cargo/jest text.
   Return `{passed, failed, skipped, failures: [{test, file:line, message, trace (10 lines)}]}`.
4. Failures also go to Tasks > Problems (same shape), so the user sees them.

**Watch:** Windows wrappers (`Platform::wrapperCommand` for gradlew/mvnw). Never write into the project: junit output goes to `AppPaths::cache`.

**Test:** one project per language with one failing test.

**Files:** new `agent/AgentToolsTests.cpp`, window side `window/MainWindowIdeTests.cpp`, `QODE.pro`, `dev-docs/agent.md`.

---

### D0. Debug adapter foundation (prerequisite for #23, #24) — ✅ DONE (steps 1, 3, 4: DapClient, the DAP backend of DebugSession, DebugAdapters with install hints; step 2's tool group rename and launching from the UI came with #23)
**New, Big. Not in the audit; needed to do #23 / #24 without two separate debuggers.**

1. `debug/DapClient`: Debug Adapter Protocol over stdio (`Content-Length` framing, like LSP; reuse the LSP framing code). Requests: initialize, launch/attach, setBreakpoints, configurationDone, threads, stackTrace, scopes, variables, evaluate, next/stepIn/stepOut/continue, disconnect. Events: stopped, output, terminated, exited.
2. An interface over `DebugSession` (JDWP) and `DapSession` so `DebugPanel`, the gutter and the `jvm_debug` tools work with both. Rename the tool group to `debug` with a per-session backend (keep the tool names, so the Claude Code skills stay valid).
3. Adapter registry like `LspServers`: lldb-dap (LLVM), `gdb -i dap` (gdb ≥ 14), debugpy (`python -m debugpy.adapter` in the venv), later js-debug.
4. Install help like the LSP installers (debugpy via pip into the project venv only with consent; lldb/gdb via the distro, shown as a command).

### 23. A native debugger behind the same tools — ✅ DONE (gdb 14+ / lldb-dap: Debug on C / C++ / Rust files and native projects, Cargo builds the binary, other programs from the Debug Program dialog (remembered per project); output box in the panel; Rust panics stop as uncaught exceptions; the chat's group renamed `debug` with `program` / `args`. QODE builds nothing for C / C++: the user builds with -g, QODE asks when the program is older than the sources)
**Audit:** New, Big. **Verdict:** Valid. Neither the user nor the chat can debug C/C++/Rust today.

**Do (after D0):**
1. Launch configs: the C/C++ run configuration's binary (qmake/CMake/Make), Cargo's target binary (`cargo build` first, then the binary from `--message-format=json`). Build in debug (`-g`, `CONFIG+=debug`) as an explicit choice.
2. Gutter breakpoints, the Debug panel, variables, stepping through the DAP backend.
3. Chat tools: the same `debug_*` shape, declared when the project has C/C++/Rust + an adapter found.
4. Windows: lldb-dap from the LLVM install (`Platform::languageServerDirs` already finds LLVM). MSVC-built binaries need `cppvsdbg` (not open source), so on Windows support MinGW/clang builds first and document the gap in dev-docs.

**Test:** an off-by-one in C, a panic in Rust: breakpoint, step, evaluate, both from the UI and the chat.

---

### 24. Python debugger and a Python server ✅ DONE: Debug on .py files / Python projects through debugpy in the venv (install offered), chat tools too; Django / Flask / FastAPI server bar (server `python` for the chat, preview target, debug by attaching to `debugpy --listen`)
**Audit:** New, Medium. **Verdict:** Valid (`dev-docs/agent.md`: "Python web apps (Flask, Django) have no QODE server").

**Do:**
1. **Server (independent of D0, do first):** detect Flask (`app.py` / `FLASK_APP`), Django (`manage.py runserver`), FastAPI (`uvicorn module:app --reload`) in the active venv. Add a `python` server id to `ideServers` with start / stop / restart / log, like `SpringBar` / `KtorBar` (a small bar or reuse `DevServerBar`). The preview can follow it (url from the log). Chat tools `server_*` work by id, and the `servers` group activates for these projects.
2. **Debugger (after D0):** debugpy via DAP for Python run configurations and the server (`python -m debugpy --listen` or launch through the adapter). `justMyCode` on.

**Test:** a Flask app: server_start from the chat, preview shows it, a breakpoint in a route stops on request.

---

### 25. Skills for the built-in chat — ✅ DONE
**Audit:** New, Medium. **Verdict:** Valid, with an adaptation step.

**Now:** 7 skills in `resources/claude-code/skills/` (android, check-ui, debug, dev-server, expo-web, fix-problems, web-app; ~24 KB total). They name tools as `mcp__qode__…` (5–12 mentions each), which the built-in chat does not use.

**Do:**
1. At chat start, pick skills by project kind (the same signal as `ideToolGroups`: web → web-app/dev-server/check-ui; android → android; jvm → debug…). **Freeze the choice with the chat** (like `toolGroups`) so the system prompt stays constant.
2. Load the text with tool names rewritten (`mcp__qode__preview_snapshot` → `preview_snapshot`). Better: keep one source with a placeholder (`{{tool:preview_snapshot}}`) that both consumers expand, so the two never drift.
3. Size: inline only the frontmatter descriptions (~100 characters each), plus a `read_skill {name}` core tool that returns the body on demand. This keeps the prefix small (the same idea as Claude Code's progressive disclosure).
4. `groupPrompt` sections and skills may overlap. Trim the duplicates.

**Test:** in a Next.js project, "check the UI of /contact" → the model calls read_skill check-ui, then follows it.

**Files:** `agent/AgentRun.cpp` (prompt), `agent/AgentTools.cpp` (read_skill), `claudecode/QodePlugin.cpp` (shared expansion), skills, `dev-docs/agent.md`, `dev-docs/claude-code.md`.

---

### 26. Optional ghost text — ✅ DONE
**Audit:** New, Big. **Verdict:** Valid but costly. Lowest priority.

**Now:** `editor/EditPredict` + `CodeEditorPredict.cpp`: local rename / parameter-list predictions, no model, nothing leaves the computer.

**Do:**
1. Off by default (Settings > Editor > "Suggest the next lines with <provider>"), with a tooltip that explains what is sent.
2. Trigger: an idle typing pause (~350 ms) at the end of a line, not inside strings/comments, never in `isSensitive` files or `.env*`.
3. Request: ~60 lines before / 20 after the caret, the file path and language. Neither Gemini nor Claude offers a fill-in-the-middle endpoint, so use a short prompt that asks for the insertion only (with `<cursor>` marked), a small fast model (Flash-Lite / Haiku), streamed, with max tokens ~128. Cancel on the next keystroke.
4. Render as grey text after the caret (an extra-selection-like paint in `CodeEditor::paintEvent`, colour from `Theme`). Tab accepts (after snippet / predict handling), Ctrl+→ accepts a word, Esc dismisses.
5. A cost guard: a per-hour request cap and a status bar indicator while on.

**Watch:** Tab is already overloaded (snippets, Emmet, predictions); define the priority order. Latency over 800 ms is useless, so drop late answers.

**Files:** new `editor/GhostText.*`, `ai/InlineClient` (reuse), `CodeEditor*`, `QODE.pro`, `dev-docs/editor.md`.

**Done (December 2026):** `editor/GhostText` + `editor/CodeEditorGhost.cpp`, View > Code Insight > Suggest Next Lines as You Type, the status bar button (requests in the last hour, cap 120). Tab order: completion popup, ghost text, snippet stops, predictions, Emmet. The 800 ms cut was dropped: Flash-Lite's first text takes 2.3–2.6 s here; typing or moving drops a late answer instead. Tried with Gemini only.

---

### 27. A checkpoint scrubber on the chat (with #20) — ✅ DONE
**Audit:** New, Medium. **Verdict:** Valid; shares #20's journal work.

**Do:**
1. Each user bubble gets "Restore to before this message" (no resend; the transcript stays). It reverts turns ≥ N with the conflict check and lists the skipped files.
2. A compact timeline in the history menu: turns with their file counts; pick one = restore.
3. "Restore" is itself one undo group, so redo goes back to now.
4. Local history already keeps versions, so name it in the conflict note ("your version is in Local History").

**Test:** restore to before turn 2, then redo → back to the latest state.

---

### 28. An allowlist editor in settings — ✅ DONE
**Audit:** New, Micro. **Verdict:** UI half of #10 (built in the same series).

**Done:** `agent/CommandRulesDialog`, opened from the model menu's Command Permissions… and from the empty chat's hint.

**Do (as planned):** a "Commands" page in the chat header menu → "Command permissions…": two lists (Always allow / Always ask) of prefixes, per project + global, with Add/Remove and the denylist shown read-only ("Always blocked: sudo, format…"). Stored in the project JSON / QODE settings, never in the repo. The chat's empty state shows "N commands allowed without asking" with a link to the dialog.

---

### 29. Sub-tasks that only read — ✅ DONE (several explore calls in one round run side by side, at most 4 at once; the UI is the row's status line, not a nested transcript view)
**Audit:** New, Big. **Verdict:** Valid.

**Do:**
1. A core tool `explore {question, paths?}`: starts a **nested** `AgentRun` with the read-only tool set (the #21 gate), its own small round cap (e.g. 12), a cheaper model of the same provider (configurable), and a fresh history (no parent prefix, so the parent cache is unaffected).
2. It returns a digest (≤ 3 KB): the answer + `path:line` evidence. The parent sees only the digest.
3. Several `explore` calls in one parent round could run concurrently. **But** tools execute on the UI thread and the network is async, so run nested runs **interleaved** (each waits on its own requests) rather than with threads. Start with serial execution, then measure.
4. UI: a collapsible "Exploring: <question>" row with the nested tool rows inside (an `AgentTurnView` in compact mode).
5. Usage: nested tokens count toward the turn's stats and cost.

**Watch:** only the parent writes. The 40-round cap applies to the parent; nested rounds have their own cap and a total budget.

**Test:** "where is the auth token refreshed and who calls it" → one explore call, fewer parent rounds, check the total tokens vs. today.

---

### 30. Background run with a finished notice — ✅ DONE (steps 1–3: typing guard, finished notice + top-bar chip, the approval notice opens the chat; step 4: another chat can be shown read only while the run goes on, with Back to It, and when the run ends there the bar offers Open It; still one run at a time, nothing is sent from a shown chat)
**Audit:** New, Big. **Verdict:** Reworked to Medium (see section 0).

**Do:**
1. **Typing guard:** before applying an edit to an open buffer, check whether the user typed in that document in the last ~2 s or it has focus with a recent keypress. If so, wait (poll ≤ 10 s, with a "waiting for you to pause typing in x.cpp" status) and then apply. The journal's "changed since" check already protects later undo.
2. **Finished notice:** when a run ends and the window is not active or the chat page is hidden, `DesktopNotify::notify("QODE finished", "<n> files changed · <title>")` (DBus on Linux; check what Windows does: `QApplication::alert` / a toast if available) plus a chip in the top bar that opens the chat.
3. **Approval waiting** notice (shares #2).
4. **Chats during a run:** allow switching to another chat while one runs (today `setBusy` disables the model button; check the history menu). The running chat keeps its `AgentRun`; its transcript updates when shown. This is the bigger part. Keep it one run at a time per project at first.

**Test:** start a run, switch to the editor and type in another file → no interference; type in the file the run edits → the edit waits; the window loses focus → a notice at the end.

---

## Part C — Android (31–38)

All of these are also in `plans/new-android-ideas-not-done-yet.md`. Remove them from that list when done.

### 31. AVD manager — ✅ DONE (no chat tool: creating stays a user action; android_run / android_status say none exist)
**Verdict:** Valid. `AndroidSdk` already locates `avdmanager` and `sdkmanager`; the bar's tooltip says "Create one with Android Studio's Device Manager or avdmanager".

**Do:**
1. Device menu → "New Emulator…": a dialog with the installed system images (`sdkmanager --list_installed` or a scan of `system-images/`), a device profile (`avdmanager list device -c`), a name, and RAM/storage defaults. Runs `avdmanager create avd -n NAME -k "system-images;android-35;google_apis;x86_64" -d pixel_9` (with `echo no |` for the custom-hardware prompt, through `Platform::setCommand` for the .bat on Windows). JAVA_HOME from QODE's JDK choice (avdmanager needs Java).
2. No image installed: offer to download one through the existing SDK dialog (`AndroidSdkDialog` / `AndroidSdkInstaller`).
3. `android_run` with no device and no AVD: the answer says so and offers creation (the model asks the user; creation itself stays a user action in the dialog, or a Dangerous tool `android_create_emulator`).
4. Delete / wipe data for existing AVDs (with confirmation).

**Files:** new `android/AvdDialog.*`, `android/AndroidEmulators.*`, `window/MainWindowAndroidDevices.cpp`, `dev-docs/android.md`.

### 32. Device mirror in the right-hand island
**Verdict:** Valid, Big. Needs an H.264 decoder.

**Do:**
1. Frames: `adb exec-out screenrecord --output-format=h264 -` (3-minute limit per run, so restart seamlessly) → decode. QtMultimedia can play a stream through `QMediaPlayer` with a custom `QIODevice` (when `QODE_HAS_MULTIMEDIA`). A fallback without Multimedia: periodic `screencap -p` at 2–4 fps (simple and works everywhere; start with this).
2. Input: map clicks to device coordinates → `adb shell input tap x y`, drags → `input swipe`, text → `input text` (escaped), plus keys (back/home/recents).
3. Panel in the island with `ElidedLabel`, no fixed width. Pause when hidden.
4. The chat: `android_screenshot` reuses the mirror's latest frame when it is fresh. A later `android_tap` tool (Dangerous) taps by coordinates or by text through `uiautomator dump`.

**Watch:** CPU use; pause when not visible. Phase 1 = screencap polling; phase 2 = h264.

### 33. Crash replay — ✅ DONE
**Verdict:** Valid (Medium). "A screenshot from just before the crash" needs a frame buffer. Realistic only with #32 running or a cheap ring of screencaps during a live-reload run, so make it optional.

**Do:** `fixAndroidCrash` adds: the app's log for the 30 s before the crash (from `LogcatView`, I and up, masked), the resumed activity at crash time (#15's helper), the screenshot after the crash, and "just before" only when the mirror's ring buffer has one.

### 34. What changed since it last worked — ✅ DONE (Local History only: no `git stash create`, nothing written into `.git`)
**Verdict:** Valid.

**Do:**
1. On each Android run (and live-reload deploy), record a snapshot id: `git stash create` (a commit object with the working tree, no change to the user's state) or, without git, a Local History mark per saved file.
2. On the first crash after a run that stayed up ≥ N seconds, Logcat shows "First crash since the last good run · Show changes".
3. The action opens a diff of the two snapshots (`git diff A B`) in the existing diff dialog, with "Fix with QODE" passing the diff (capped, masked) plus the crash.

**Watch:** `git stash create` writes objects into `.git` (no refs; they are garbage-collected later). That is in the project folder, but inside git's own store. Confirm this is acceptable, or use Local History only.

### 35. Gradle build doctor — ✅ DONE (Project > Gradle Build Doctor… and the Gradle panel's ⚡; builds compared through a new history file the init script appends to; chat tool gradle_doctor in its own group "gradle")
**Verdict:** Valid.

**Do:** read `gradle.properties` (`org.gradle.configuration-cache`, `org.gradle.caching`, `org.gradle.parallel`, `org.gradle.jvmargs` -Xmx), the build scripts (kapt plugin while KSP is available for that processor: Room, Hilt, Moshi), the task timings (`GradleTasks` timings: tasks that never report UP-TO-DATE across two runs, the slowest tasks). A report dialog with findings + "Fix" where the edit is safe (gradle.properties line; journaled when done by the chat). Chat tool `gradle_doctor` (group `jvm_debug` or a new `gradle` group; check the token cost).

### 36. Deep-link launcher — ✅ DONE (device menu > Launch Activity or Deep Link…; navigation deep links from res/navigation and uriPattern too; extras in the chat tool as name=value strings)
**Verdict:** Valid.

**Do:** parse the merged or main manifest (the `AndroidProject` manifest reader): activities, exported flags, intent filters (actions, categories, data scheme/host/path). A dialog: pick an activity or deep link, fill the extras form (string/int/bool), launch with `adb shell am start -n pkg/.Activity --es k v` or `-a android.intent.action.VIEW -d "scheme://host/path"`. A chat tool `android_launch {activity|uri, extras}` (Dangerous).

### 37. Preview gallery for @Preview — ✅ DONE (Whole module scope with a grid under file headings; Dark / 150% variant toggles in both scopes, no helper change needed: the request already carried uiMode / fontScale; cache keyed by the file's dependency closure; chat tool compose_previews in group android)
**Verdict:** Valid.

**Do:** `PreviewRenderer` renders all `@Preview` functions of a module (it renders one today). A grid page in the Compose Preview panel with variants (default / dark `uiMode` / fontScale 1.5) as extra render parameters in `QodePreview.java`. A cache per function + source hash. A chat tool `compose_previews {file?}` returns the images, scaled small (token budget!), for the screens the chat touched.

### 38. Strings filled in, then marked for review — ✅ DONE (Translate Missing… in the strings table with the inline edit's model, one request per language; plural forms of the target language; plain text asked for and escaped by QODE; placeholder check; review marks per project with Mark Reviewed, a filter, and hand edits counting as review)
**Verdict:** Valid. `ValuesTable` has missing-translation marks and Add Language.

**Do:** "Translate missing" in the strings table: one request to the chat provider with the default strings + the target language (aapt2 escaping rules in the prompt; placeholders `%1$s` must survive, so validate them). Write through `ResourceXml` (the existing edit path, undoable). Mark the new rows "needs review" (stored per project in QODE's config, not in the XML), shown as a badge and a filter in the table. "Mark reviewed" clears it.

---

## Part D — Onboarding (39–40)

### 39. First-run setup on the welcome page — ✅ DONE
**Verdict:** Valid.

**Do:** when no Gemini key, no Claude key and no signed-in `claude` CLI are found (check `AiEnv::apiKey` for both providers + `ClaudeCodeInfo` login state), `editor/WelcomePage` shows a card: "Set up QODE chat": Gemini key… / Claude key… (the existing `AiKeyDialog`) / Use Claude Code (when the CLI is installed; opens that page, where sign-in happens — the sign-in check is an async `claude auth status`, so it is not run for the welcome page). Dismissible ("Don't show again" in settings). Keys stay in the owner-only files (unchanged path).

### 40. What's new, from the copy already in the app — ✅ DONE
**Verdict:** Valid, with a different source (see section 0).

**Do:**
1. Add `packaging/changelog` to `resources/qode.qrc` (or generate a small `whats-new.md` from it at build time). Copying the file is simplest and keeps one source.
2. Help > What's New in QODE: parse the Debian changelog entries (`qode (X) …`, `  * …` lines) and show the running version's entry (plus earlier ones below) in a `MarkdownView` dialog. No network.
3. After an upgrade (the stored last-seen version < `QODE_VERSION`), show a small "QODE was updated to X · What's new" notice once, on all platforms (the Windows installer has no postinst).

---

### 11b. OAuth sign-in for MCP servers over HTTP
**From #11 step 4, phase 2.** Hosted servers that only sign in with OAuth (a 401 whose `WWW-Authenticate` names `resource_metadata`) cannot be used yet: QODE says so and points to token headers. Do: protected-resource metadata → authorization-server metadata, dynamic client registration, PKCE with a browser round trip to a localhost redirect listener, tokens (and refresh) stored owner-only under QODE's config, a Sign In button on the server's form. **Files:** `mcp/McpHttp.*`, new `mcp/McpOAuth.*`, `mcp/McpDialog.*`, `dev-docs/agent.md`.

---

## Not in the audit, found while checking

- `run_command` "Allow for this chat" arms every command (covered by #10). Worth doing early: it is the biggest safety gap in the chat today.
- `git_diff` output does not pass `maskSecrets` (check), which matters once it no longer asks (#2).
- `ContextMeter` lives in `claudecode::` but would be shared (#7). Move it when it is first reused.
- The skills hard-code `mcp__qode__` names (#25). A shared placeholder avoids drift.
