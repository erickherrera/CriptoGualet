import { DownloadButton } from "@/components/DownloadButton";
import { ArrowUpRightIcon } from "@/components/Icons";
import { getLatestRelease } from "@/lib/releases";
import { RELEASES_URL, REPO_URL } from "@/lib/release-utils";

const PILLARS = [
  {
    title: "Non-custodial",
    description:
      "Private keys are encrypted locally with SQLCipher and hardware-bound secrets. Nothing leaves your machine.",
  },
  {
    title: "Open standards",
    description:
      "BIP-39 and BIP-44 derivation, TOTP two-factor auth, memory wiping, and verifiable SHA-256 releases.",
  },
  {
    title: "Native desktop",
    description:
      "Built in C++20 and Qt6 for responsive performance across Windows, Linux, and macOS.",
  },
] as const;

export default async function HomePage() {
  const release = await getLatestRelease();

  return (
    <div className="relative flex min-h-screen flex-col overflow-x-clip">
      {/* Subtle ambient radial light behind hero */}
      <div
        aria-hidden="true"
        className="pointer-events-none fixed inset-x-0 top-0 -z-10 h-[560px] bg-[radial-gradient(ellipse_60%_50%_at_50%_-10%,rgba(24,24,27,0.06),transparent)] dark:bg-[radial-gradient(ellipse_60%_50%_at_50%_-10%,rgba(255,255,255,0.07),transparent)]"
      />

      {/* Minimal Header */}
      <header className="mx-auto flex w-full max-w-5xl items-center justify-between px-6 py-7 sm:px-10">
        <a
          href="#"
          className="inline-flex items-center gap-2.5 text-sm font-medium tracking-[-0.02em] text-zinc-950 dark:text-zinc-50"
        >
          <img
            src="/logo-256.png"
            alt="CriptoGualet logo"
            width={24}
            height={24}
            className="h-6 w-6 object-contain dark:invert"
          />
          <span>CriptoGualet</span>
        </a>

        <a
          href={REPO_URL}
          target="_blank"
          rel="noopener noreferrer"
          className="inline-flex items-center gap-1 text-sm text-zinc-500 transition-colors hover:text-zinc-950 dark:text-zinc-400 dark:hover:text-zinc-50"
        >
          GitHub
          <ArrowUpRightIcon className="h-3.5 w-3.5" />
        </a>
      </header>

      {/* Main Hero */}
      <main className="mx-auto flex w-full max-w-5xl flex-1 flex-col items-center justify-center px-6 pb-20 pt-10 text-center sm:px-10">
        <div className="mb-8 flex h-[64px] w-[64px] items-center justify-center">
          <img
            src="/logo-256.png"
            alt=""
            width={64}
            height={64}
            className="h-[64px] w-[64px] object-contain dark:invert"
          />
        </div>

        <p className="mb-5 font-mono text-[11px] uppercase tracking-[0.18em] text-zinc-500 dark:text-zinc-400">
          Open source &middot; {release.tagName}
        </p>

        <h1 className="max-w-xl text-4xl font-semibold tracking-[-0.045em] text-zinc-950 sm:text-6xl dark:text-zinc-50">
          Your keys. Your device.
        </h1>

        <p className="mt-5 max-w-md text-[15px] leading-relaxed text-zinc-600 sm:text-base dark:text-zinc-400">
          A minimalist, non-custodial desktop wallet for Bitcoin, Ethereum, and
          Litecoin.
        </p>

        <div className="mt-10 w-full">
          <DownloadButton release={release} />
        </div>

        {/* Quiet 3-column summary */}
        <section
          aria-label="Key principles"
          className="mt-24 grid w-full max-w-3xl grid-cols-1 gap-8 border-t border-zinc-200/80 pt-12 text-left sm:grid-cols-3 sm:gap-10 dark:border-zinc-800/80"
        >
          {PILLARS.map((pillar) => (
            <div key={pillar.title}>
              <h2 className="text-sm font-medium tracking-[-0.01em] text-zinc-950 dark:text-zinc-100">
                {pillar.title}
              </h2>
              <p className="mt-2 text-[13px] leading-relaxed text-zinc-500 dark:text-zinc-400">
                {pillar.description}
              </p>
            </div>
          ))}
        </section>
      </main>

      {/* Minimal Footer */}
      <footer className="mx-auto flex w-full max-w-5xl flex-col items-center justify-between gap-4 border-t border-zinc-200/70 px-6 py-7 text-xs text-zinc-500 sm:flex-row sm:px-10 dark:border-zinc-800/70 dark:text-zinc-400">
        <p>&copy; 2026 CriptoGualet &middot; MIT License</p>
        <div className="flex items-center gap-5">
          <a
            href={REPO_URL}
            target="_blank"
            rel="noopener noreferrer"
            className="transition-colors hover:text-zinc-950 dark:hover:text-zinc-100"
          >
            Source
          </a>
          <a
            href={RELEASES_URL}
            target="_blank"
            rel="noopener noreferrer"
            className="transition-colors hover:text-zinc-950 dark:hover:text-zinc-100"
          >
            Releases
          </a>
          {release.checksumsUrl && (
            <a
              href={release.checksumsUrl}
              target="_blank"
              rel="noopener noreferrer"
              className="transition-colors hover:text-zinc-950 dark:hover:text-zinc-100"
            >
              Checksums
            </a>
          )}
        </div>
      </footer>
    </div>
  );
}
