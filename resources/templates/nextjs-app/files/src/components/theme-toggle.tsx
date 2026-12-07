"use client";

import { Moon, Sun } from "lucide-react";

import { Button } from "@/components/ui/button";

// Switches between light and dark and remembers the choice (the layout's script applies it on the next visit).
export function ThemeToggle() {
  function toggle() {
    const dark = document.documentElement.classList.toggle("dark");
    try {
      localStorage.setItem("theme", dark ? "dark" : "light");
    } catch {}
  }

  return (
    <Button variant="ghost" size="icon" onClick={toggle} aria-label="Toggle theme">
      <Sun className="hidden dark:block" />
      <Moon className="dark:hidden" />
    </Button>
  );
}
