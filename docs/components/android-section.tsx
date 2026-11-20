import Image from "next/image";
import {
  Bug,
  Eye,
  ListChecks,
  MessageSquareCode,
  PackageOpen,
  Palette,
  ScrollText,
  Smartphone,
  Zap,
} from "lucide-react";

import { AndroidIcon, KotlinIcon } from "@/components/brand-icons";

// "Android" is only ever a descriptor here (Android app, Android SDK, Android lint), never a product name, and is
// never plural or possessive (Google's Android brand guidelines). The robot carries its attribution in the notes below.

const tools = [
  {
    icon: Zap,
    color: "#3ddc84",
    title: "Live reload on save",
    body: "Run builds, installs and starts the app on your phone or emulator. After that, every save rebuilds and restarts it, about two seconds for a small change.",
  },
  {
    icon: Smartphone,
    color: "#7b8cff",
    title: "Devices and emulators",
    body: "Phones show up the moment you plug them in. Start an emulator, take a screenshot, open a device shell, clear data or reboot from one menu.",
  },
  {
    icon: ScrollText,
    color: "#ffb454",
    title: "Logcat beside your code",
    body: "Your app's lines only, one entry per message, with the query syntax you know: tag:, package:mine, level:, is:crash.",
  },
  {
    icon: Bug,
    color: "#ff6b8b",
    title: "Debug on the device",
    body: "Breakpoints in activities and composables, steps and variables, on a real phone or an emulator. Instrumented tests too.",
  },
  {
    icon: ListChecks,
    color: "#5ee0ff",
    title: "Build check and lint",
    body: "Each save compiles Kotlin, links the resources and merges the manifest in the background. Android lint results come with quick fixes and suppressions.",
  },
  {
    icon: Palette,
    color: "#c58bff",
    title: "Resources that click",
    body: "Completion for R.string and @color, Go to Definition, colour swatches with a picker, vector drawable previews and manifest completion from the SDK.",
  },
  {
    icon: Eye,
    color: "#3ddc84",
    title: "Compose previews, on the phone",
    body: "▶ Run Preview over every @Preview opens that composable alone on the device, and live reload keeps it current.",
  },
  {
    icon: PackageOpen,
    color: "#ffb454",
    title: "SDK without the hunt",
    body: "Finds your Android SDK, shows what the project still needs and installs it. No SDK yet? QODE downloads the command-line tools for you.",
  },
  {
    icon: MessageSquareCode,
    color: "#7b8cff",
    title: "The chat can run it",
    body: "The QODE chat and Claude Code can build and start the app, read Logcat, check the build and look at a screenshot of the device.",
  },
];

const stack = ["Kotlin", "Jetpack Compose", "Gradle and AGP 9", "Material 3", "API 24 to 37"];

export function AndroidSection() {
  return (
    <section id="android" className="relative z-10 mx-auto max-w-7xl px-6 pb-28 lg:px-10 lg:pb-40">
      <div className="android-glow" aria-hidden />

      {/* Heading */}
      <div className="relative grid gap-10 lg:grid-cols-[1.1fr_0.9fr] lg:items-end">
        <div>
          <p className="eyebrow inline-flex items-center gap-2.5 !text-[#3ddc84]">
            <AndroidIcon className="size-4" /> Android app development
          </p>
          <h2 className="font-display mt-6 text-5xl leading-[0.95] sm:text-7xl">
            From save to phone <em className="text-gradient-android">in two seconds.</em>
          </h2>
        </div>
        <div className="flex flex-col gap-6">
          <p className="text-lg leading-relaxed text-muted-foreground">
            Write Kotlin and Jetpack Compose, press F5, and the app runs on your
            phone or emulator. Keep typing: every save puts the new build on the
            device. Start from the Android App template, or open the project you
            already have.
          </p>
          <ul className="flex flex-wrap gap-2" aria-label="Supported stack">
            {stack.map((s, i) => (
              <li
                key={s}
                className="font-code inline-flex items-center gap-1.5 rounded-full border border-border bg-white/[0.03] px-3 py-1 text-xs text-foreground"
              >
                {i === 0 && <KotlinIcon className="size-3" />}
                {s}
              </li>
            ))}
          </ul>
        </div>
      </div>

      {/* Showcase: the editor, live, with the phone beside it */}
      <div className="relative mt-16 sm:pr-[17%]">
        <div className="image-frame image-frame-android">
          <Image
            src="/screenshots/android-live.png"
            alt="QODE running a Jetpack Compose app with live reload: the Android bar with device, Run and Live, a ▶ Run Preview lens over a @Preview function, and the Logcat panel showing the app's lines"
            width={1920}
            height={1080}
            unoptimized
            className="h-auto w-full rounded-xl"
          />
        </div>
        <figure className="phone absolute -bottom-10 right-0 hidden w-[19%] sm:block">
          <div className="phone-screen">
            <Image
              src="/screenshots/android-phone.png"
              alt="The app on the emulator: a progress ring at 100% and four habits ticked"
              width={540}
              height={1212}
              unoptimized
              className="h-auto w-full"
            />
          </div>
        </figure>
        <div className="font-code absolute -top-4 left-6 inline-flex items-center gap-2 rounded-full border border-[#3ddc84]/40 bg-black/80 px-3.5 py-1.5 text-xs text-[#3ddc84] backdrop-blur">
          <span className="live-dot" aria-hidden /> Live · saved, rebuilt, restarted
        </div>
      </div>

      {/* Tools */}
      <div className="mt-24 grid gap-4 md:grid-cols-2 lg:grid-cols-3">
        {tools.map(({ icon: Icon, color, title, body }) => (
          <article key={title} className="panel p-7">
            <span
              className="mb-7 inline-grid size-11 place-items-center rounded-xl border"
              style={{ color, borderColor: `${color}55`, background: `${color}14`, boxShadow: `0 0 28px -6px ${color}66` }}
            >
              <Icon className="size-5" aria-hidden />
            </span>
            <h3 className="text-lg font-semibold tracking-tight">{title}</h3>
            <p className="mt-2.5 text-sm leading-relaxed text-muted-foreground">{body}</p>
          </article>
        ))}
      </div>

      {/* Crash to fix */}
      <div className="mt-24 grid items-center gap-12 lg:grid-cols-[0.75fr_1.25fr]">
        <div>
          <p className="eyebrow !text-[#ff6b8b]">When it crashes</p>
          <h3 className="font-display mt-6 text-4xl leading-[1] sm:text-5xl">
            The stack trace points <em className="text-gradient">at your line.</em>
          </h3>
          <p className="mt-6 max-w-md text-muted-foreground">
            A crash shows up as a single Logcat entry. Your own frames are links
            to the source, and Fix with QODE hands the trace and the right files
            to the chat. ANRs are flagged too, and every save gets an Android
            build check, so most mistakes never reach the device.
          </p>
        </div>
        <div className="image-frame">
          <Image
            src="/screenshots/android-crash.png"
            alt="An IllegalStateException in the Logcat panel, filtered with is:crash, with Fix with QODE next to it and the project's frames linked; the editor shows the line that threw"
            width={1650}
            height={1020}
            unoptimized
            className="h-auto w-full rounded-xl"
          />
        </div>
      </div>

      <p className="mt-14 max-w-3xl text-[0.7rem] leading-relaxed text-muted-foreground/70">
        The Android robot is reproduced or modified from work created and shared by Google and used according to
        terms described in the{" "}
        <a
          className="underline decoration-border underline-offset-2 hover:text-foreground"
          href="https://creativecommons.org/licenses/by/3.0/"
        >
          Creative Commons 3.0 Attribution License
        </a>
        . Android is a trademark of Google LLC. Kotlin and the Kotlin logo are trademarks of JetBrains s.r.o. QODE
        is not affiliated with or endorsed by Google or JetBrains.
      </p>
    </section>
  );
}
