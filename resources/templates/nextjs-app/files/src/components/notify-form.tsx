"use client";

import { useState } from "react";
import { ArrowRight, Check } from "lucide-react";

import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";

// A client component with local state: replace the submit handler with a server action or an API route.
export function NotifyForm() {
  const [email, setEmail] = useState("");
  const [sent, setSent] = useState(false);
  const valid = /^[^\s@]+@[^\s@]+\.[^\s@]+$/.test(email);

  if (sent) {
    return (
      <p className="flex h-8 items-center gap-2 text-sm text-muted-foreground">
        <Check className="size-4 text-foreground" />
        Thanks, we will write to <span className="font-medium text-foreground">{email}</span>.
      </p>
    );
  }

  return (
    <form
      className="flex w-full max-w-sm gap-2"
      onSubmit={(event) => {
        event.preventDefault();
        if (valid) setSent(true);
      }}
    >
      <Input
        type="email"
        placeholder="you@example.com"
        value={email}
        onChange={(event) => setEmail(event.target.value)}
        aria-label="Email address"
      />
      <Button type="submit" disabled={!valid}>
        Notify me
        <ArrowRight data-icon="inline-end" />
      </Button>
    </form>
  );
}
