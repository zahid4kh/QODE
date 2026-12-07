import Link from "next/link";

import { ThemeToggle } from "@/components/theme-toggle";
import { buttonVariants } from "@/components/ui/button";
import { site } from "@/lib/site";
import { cn } from "@/lib/utils";

const links = [
  { href: "https://nextjs.org/docs", label: "Next.js" },
  { href: "https://tailwindcss.com/docs", label: "Tailwind" },
  { href: "https://ui.shadcn.com/docs/components", label: "Components" },
];

export function SiteHeader() {
  return (
    <header className="sticky top-0 z-10 border-b bg-background/80 backdrop-blur">
      <div className="mx-auto flex h-14 max-w-5xl items-center justify-between px-6">
        <Link href="/" className="flex items-center gap-2 font-medium tracking-tight">
          <span className="grid size-6 place-items-center rounded-md bg-foreground text-background">
            <span className="size-2 bg-background" />
          </span>
          {site.name}
        </Link>
        <nav className="flex items-center gap-1">
          {links.map((link) => (
            <a
              key={link.href}
              href={link.href}
              target="_blank"
              rel="noreferrer"
              className={cn(buttonVariants({ variant: "ghost", size: "sm" }), "hidden text-muted-foreground sm:inline-flex")}
            >
              {link.label}
            </a>
          ))}
          <ThemeToggle />
        </nav>
      </div>
    </header>
  );
}
