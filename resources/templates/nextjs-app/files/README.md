# {{appName}}

A [Next.js](https://nextjs.org) app (App Router) with TypeScript, [Tailwind CSS 4](https://tailwindcss.com) and [shadcn/ui](https://ui.shadcn.com) components.

## Run it

```sh
{{packageManager}} install
{{packageManager}} run dev
```

Then open http://localhost:3000. In QODE, F5 (or the server bar's ▶) starts the dev server and shows the page in the web preview.

## Scripts

| Script | What it does |
| --- | --- |
| `dev` | Development server with Fast Refresh (Turbopack) |
| `build` | Production build |
| `start` | Serves the production build |
{{#if eslint}}
| `lint` | ESLint with Next.js' rules |
{{/if}}
| `typecheck` | Generates the route types and runs the TypeScript compiler |

## Layout

- `src/app/`: routes. `layout.tsx` wraps every page, `page.tsx` is `/`, `globals.css` holds the theme (colours, radius, fonts).
- `src/components/ui/`: shadcn/ui components, copied into the project so you can change them. Add more with `npx shadcn@latest add <name>`.
- `src/components/`: the starter page's own components (header, theme toggle, form).
- `src/lib/`: helpers (`cn` for class names, `site.ts` for the app's name).

The theme is black and white in both light and dark mode; change the variables in `globals.css` to give it colour.
