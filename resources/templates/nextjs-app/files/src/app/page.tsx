import { ArrowUpRight, Blocks, FilePen, Route } from "lucide-react";

import { NotifyForm } from "@/components/notify-form";
import { SiteHeader } from "@/components/site-header";
import { Badge } from "@/components/ui/badge";
import { buttonVariants } from "@/components/ui/button";
import { Card, CardContent, CardDescription, CardHeader, CardTitle } from "@/components/ui/card";
import { Separator } from "@/components/ui/separator";
import { site } from "@/lib/site";
import { cn } from "@/lib/utils";

const steps = [
  {
    icon: FilePen,
    title: "Edit the page",
    text: "This page is src/app/page.tsx. Save a change and the preview updates in place.",
    code: "src/app/page.tsx",
  },
  {
    icon: Blocks,
    title: "Add components",
    text: "Buttons, cards and inputs are in src/components/ui. Add more from shadcn/ui.",
    code: "npx shadcn@latest add dialog",
  },
  {
    icon: Route,
    title: "Add routes",
    text: "Every folder in src/app with a page.tsx becomes a route, like /about.",
    code: "src/app/about/page.tsx",
  },
];

const stack = ["Next.js 16", "React 19", "TypeScript", "Tailwind CSS 4", "shadcn/ui"];

export default function Home() {
  return (
    <>
      <SiteHeader />
      <main className="flex-1">
        <section className="relative overflow-hidden">
          <div aria-hidden className="bg-grid absolute inset-0 -z-10" />
          <div className="mx-auto flex max-w-5xl flex-col items-center px-6 pt-24 pb-20 text-center sm:pt-32">
            <Badge variant="outline" className="mb-6 bg-background">
              <span className="size-1.5 rounded-full bg-foreground" />
              Ready to build
            </Badge>
            <h1 className="max-w-3xl text-5xl font-semibold tracking-tighter text-balance sm:text-7xl">{site.name}</h1>
            <p className="mt-6 max-w-xl text-lg text-balance text-muted-foreground">
              A clean, monochrome starting point. Everything here is yours to change, from the colours in globals.css to
              this sentence.
            </p>
            <div className="mt-10 flex flex-wrap items-center justify-center gap-3">
              <a href="#start" className={buttonVariants({ size: "lg" })}>
                Start building
              </a>
              <a
                href="https://nextjs.org/docs/app"
                target="_blank"
                rel="noreferrer"
                className={cn(buttonVariants({ variant: "outline", size: "lg" }), "bg-background")}
              >
                Read the docs
                <ArrowUpRight data-icon="inline-end" />
              </a>
            </div>
            <ul className="mt-14 flex flex-wrap justify-center gap-x-6 gap-y-2 font-mono text-xs text-muted-foreground">
              {stack.map((item) => (
                <li key={item}>{item}</li>
              ))}
            </ul>
          </div>
        </section>

        <Separator />

        <section id="start" className="mx-auto max-w-5xl scroll-mt-14 px-6 py-20">
          <h2 className="text-2xl font-semibold tracking-tight">Where to start</h2>
          <p className="mt-2 text-muted-foreground">Three places you will touch first.</p>
          <div className="mt-10 grid gap-4 sm:grid-cols-3">
            {steps.map((step, i) => (
              <Card key={step.title} className="transition-shadow hover:ring-foreground/25">
                <CardHeader>
                  <div className="mb-4 flex items-center justify-between">
                    <step.icon className="size-5" />
                    <span className="font-mono text-xs text-muted-foreground">0{i + 1}</span>
                  </div>
                  <CardTitle>{step.title}</CardTitle>
                  <CardDescription>{step.text}</CardDescription>
                </CardHeader>
                <CardContent className="mt-auto">
                  <code className="block truncate rounded-md bg-muted px-2 py-1.5 font-mono text-xs">{step.code}</code>
                </CardContent>
              </Card>
            ))}
          </div>
        </section>

        <Separator />

        <section className="mx-auto flex max-w-5xl flex-col items-start justify-between gap-6 px-6 py-20 sm:flex-row sm:items-center">
          <div>
            <h2 className="text-2xl font-semibold tracking-tight">An interactive example</h2>
            <p className="mt-2 max-w-md text-muted-foreground">
              A client component with state, in src/components/notify-form.tsx.
            </p>
          </div>
          <NotifyForm />
        </section>
      </main>

      <footer className="border-t">
        <div className="mx-auto flex max-w-5xl flex-col justify-between gap-2 px-6 py-6 text-sm text-muted-foreground sm:flex-row">
          <span>{site.name}</span>
          <span>Built with Next.js, Tailwind CSS and shadcn/ui</span>
        </div>
      </footer>
    </>
  );
}
