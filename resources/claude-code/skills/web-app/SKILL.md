---
name: web-app
description: Work on a JavaScript / TypeScript web app (Next.js, Vite, SvelteKit, Nuxt, Astro ...) inside QODE: learn what the app is and whether it can run, get its dev server going, look at the page, and debug it with the server log, the browser console, the editor's diagnostics and the language servers' logs. Use when starting on a web app, when a page is broken, blank, stale or shows an error, and when a fix does not show up.
---

# A web app in QODE

QODE runs the app's dev server from its toolbar, shows its page in the web preview, and runs the TypeScript, CSS, Tailwind and ESLint language servers for the editor. Work with those, never next to them.

## Start here

Call `mcp__qode__web_project_info`. It answers with the framework, the versions installed, the scripts, the package manager, whether `node_modules` is installed, the config files, the routes (every page, API route and generated file with the file that defines it), the dev server's state and url, the web language servers and the preview, and `next_steps`. Act on the steps in order:

- **Dependencies not installed**: nothing runs yet. Offer to install (`<manager> install` with Bash in the app folder). If the user just created the project, QODE may already be installing in its terminal: check `mcp__qode__terminal_output` first instead of starting a second install.
- **Server stopped**: when the user wants to see or try the app, offer to start it, or start it when the request needs it running (`mcp__qode__server_start`, the user approves). Do not start it for a question about the code.
- **Env variables not set** (`env.missing`): the code reads them without a fallback and no .env file the dev server loads sets them, so the pages that need them fail here. Tell the user which ones and where they are read; they set them in QODE's .env editor (key button in the dev server bar, it lists them with Add). Never read or write .env files yourself and never invent values for keys. `env.undefined_in_browser` lists variables browser code reads without the public prefix (`NEXT_PUBLIC_`, `VITE_`): undefined there even when set.
- **Language servers not installed**: say what they add (type errors in the editor and in `get_diagnostics`, completion, auto-imports, Tailwind class help) and offer to set them up. After a yes, `mcp__qode__install_language_server` with `typescript` sets up all the web servers in one install.

## After a change

1. `mcp__qode__get_diagnostics` for the files you changed: TypeScript and ESLint errors as the editor sees them, faster than a build.
2. The dev server reloads by itself (Fast Refresh / HMR). Look at the page: `mcp__qode__preview_screenshot` (the check-ui skill has the details, including phone and desktop sizes).
3. After a refactor, a dependency upgrade or a change to shared code (layouts, providers, middleware, config), check every page at once: `mcp__qode__preview_check_routes` loads each page in the preview and answers with one table (HTTP status, time, error overlay, hydration errors, console errors, failed requests) and details for the pages with problems. Dynamic routes need values: pass `params` (`["slug=hello-world"]`) or `paths` (`["/blog/hello-world"]`) taken from the code or the data, never invented; QODE keeps them for the next check. `include` limits it to part of the app.
4. Restart (`mcp__qode__server_restart`) only for what hot reload does not pick up: the framework config (`next.config.ts`, `vite.config.ts`), `tsconfig.json` paths, `.env` files, newly installed packages, middleware / proxy files in some versions.

## When something is wrong

Look on both sides before changing code:

- **Server side**: `mcp__qode__server_log` (`grep: "error|warn"`): build and compile errors, errors in server components, API routes and server actions, a port already in use.
- **Browser side**: `mcp__qode__preview_console`: hydration mismatches, client component errors, missing modules in the browser bundle. `mcp__qode__preview_network`: requests that failed (an API route answering 500, a 404 image) or were slow, with the page that made them.
- **Editor side**: `mcp__qode__get_problems` / `get_diagnostics`. When they look empty or wrong for a file that clearly has errors (or the user says completion stopped working), `mcp__qode__check_language_servers` and `mcp__qode__language_server_log` (`server: "typescript"`, or `path`) show whether the server is running, still loading the project, or crashing, and why.

**Hard restart.** When the page keeps showing an error you have already fixed, shows an old version, or a build error survives a plain restart, the framework's dev cache is stale or corrupt. Tell the user, then `mcp__qode__server_restart` with `clean: true`: QODE stops the server, deletes the dev cache (`.next`, `node_modules/.vite`, `.svelte-kit` ...; `web_project_info` lists which exist) and starts it again. Never delete those folders with Bash while the server runs.

## Next.js notes

- The App Router lives in `src/app` or `app` (`web_project_info`'s `routes` says which and lists the pages): a folder with `page.tsx` is a route, `layout.tsx` wraps its children, `"use client"` marks a client component.
- Newer Next.js versions write an `AGENTS.md` with version notes and point at their own docs in `node_modules/next/dist/docs/`. Read them before using an API you are unsure of: they match the installed version.
- With `cacheComponents` on, code that reads request data or the current time must sit inside `<Suspense>` or a cached function; the server log names the route and the call when it is not.
