"use client";

import { useEffect, useId, useState } from "react";
import {
  detectPlatform,
  detectPlatformAsync,
  type DetectedPlatform,
} from "@/lib/os-detect";
import {
  formatBytes,
  selectAssetForPlatform,
  type ReleaseAsset,
  type ReleaseInfo,
} from "@/lib/release-utils";
import {
  AppleIcon,
  ArrowUpRightIcon,
  CheckIcon,
  ChevronDownIcon,
  DownloadArrowIcon,
  LinuxIcon,
  WindowsIcon,
} from "./Icons";

interface DownloadButtonProps {
  release: ReleaseInfo;
}

function PlatformIcon({
  os,
  className,
}: {
  os: DetectedPlatform["os"];
  className?: string;
}) {
  switch (os) {
    case "windows":
      return <WindowsIcon className={className} />;
    case "macos":
      return <AppleIcon className={className} />;
    case "linux":
      return <LinuxIcon className={className} />;
    default:
      return <DownloadArrowIcon className={className} />;
  }
}

export function DownloadButton({ release }: DownloadButtonProps) {
  const [detected, setDetected] = useState<DetectedPlatform | null>(null);
  const [started, setStarted] = useState(false);
  const [showOther, setShowOther] = useState(false);
  const panelId = useId();

  useEffect(() => {
    let active = true;
    // Set sync detection immediately so the label resolves on the first client frame.
    setDetected(detectPlatform());
    void detectPlatformAsync().then((refined) => {
      if (active) setDetected(refined);
    });
    return () => {
      active = false;
    };
  }, []);

  const asset: ReleaseAsset | null = detected
    ? selectAssetForPlatform(release, detected)
    : null;

  const isMacPending = detected?.os === "macos" && !asset;
  const isResolving = detected === null;

  const buttonLabel = isResolving
    ? "Download"
    : started
      ? "Download started"
      : isMacPending
        ? "Windows & Linux available"
        : asset
          ? `Download for ${detected.label}`
          : "View desktop releases";

  const href = asset ? asset.url : release.releaseUrl;
  const isDirectDownload = Boolean(asset);

  const metaLine = isResolving
    ? `${release.tagName} · Detecting operating system`
    : asset
      ? [
          release.tagName,
          detected?.os === "macos" && /arm64/i.test(asset.name)
            ? `${asset.formatLabel} (Apple Silicon)`
            : asset.formatLabel,
          formatBytes(asset.size),
        ]
          .filter(Boolean)
          .join(" · ")
      : isMacPending
        ? `${release.tagName} · macOS build coming soon`
        : "Available for Windows, Linux, and macOS";

  const handleDownloadClick = () => {
    if (!isDirectDownload) return;
    setStarted(true);
    window.setTimeout(() => setStarted(false), 2600);
  };

  return (
    <div className="flex flex-col items-center">
      <a
        href={href}
        onClick={handleDownloadClick}
        {...(isDirectDownload
          ? { download: asset?.name }
          : { target: "_blank", rel: "noopener noreferrer" })}
        aria-live="polite"
        data-os={detected?.os ?? "detecting"}
        className="group relative inline-flex h-14 min-w-[272px] items-center justify-center gap-3 rounded-full bg-zinc-950 px-8 text-[15px] font-medium tracking-[-0.01em] text-white shadow-[0_8px_30px_rgba(9,9,11,0.14)] transition-all duration-200 hover:-translate-y-0.5 hover:bg-zinc-800 hover:shadow-[0_14px_36px_rgba(9,9,11,0.2)] active:translate-y-0 focus-visible:outline-2 focus-visible:outline-offset-4 focus-visible:outline-zinc-900 dark:bg-white dark:text-zinc-950 dark:shadow-[0_8px_30px_rgba(255,255,255,0.08)] dark:hover:bg-zinc-200 dark:hover:shadow-[0_14px_36px_rgba(255,255,255,0.14)] dark:focus-visible:outline-white"
      >
        {started ? (
          <CheckIcon className="h-[18px] w-[18px] shrink-0" />
        ) : (
          <PlatformIcon
            os={detected?.os ?? "unknown"}
            className="h-[18px] w-[18px] shrink-0 transition-transform duration-200 group-hover:scale-105"
          />
        )}
        <span className="whitespace-nowrap">{buttonLabel}</span>
        {!isDirectDownload && !isResolving && (
          <ArrowUpRightIcon className="h-4 w-4 shrink-0 opacity-60 transition-transform duration-200 group-hover:translate-x-0.5 group-hover:-translate-y-0.5" />
        )}
      </a>

      <div className="mt-4 flex flex-wrap items-center justify-center gap-x-2.5 gap-y-1 font-mono text-xs text-zinc-500 dark:text-zinc-400">
        <span>{metaLine}</span>
        <span aria-hidden="true" className="text-zinc-300 dark:text-zinc-700">
          /
        </span>
        <button
          type="button"
          onClick={() => setShowOther((prev) => !prev)}
          aria-expanded={showOther}
          aria-controls={panelId}
          className="inline-flex cursor-pointer items-center gap-1 underline-offset-4 transition-colors hover:text-zinc-900 hover:underline dark:hover:text-zinc-100"
        >
          All downloads
          <ChevronDownIcon
            className={`h-3 w-3 transition-transform duration-200 ${
              showOther ? "rotate-180" : ""
            }`}
          />
        </button>
      </div>

      {showOther && (
        <div
          id={panelId}
          className="mt-6 w-full max-w-md rounded-2xl border border-zinc-200/90 bg-white/80 p-5 text-left backdrop-blur-sm dark:border-zinc-800/90 dark:bg-zinc-900/60"
        >
          <div className="space-y-4 text-xs">
            <PlatformGroup
              label="Windows"
              icon={<WindowsIcon className="h-3.5 w-3.5" />}
              assets={release.windows.all}
              emptyText="No Windows assets in this release."
            />
            <div className="h-px bg-zinc-200/70 dark:bg-zinc-800/80" />
            <PlatformGroup
              label="Linux"
              icon={<LinuxIcon className="h-3.5 w-3.5" />}
              assets={release.linux.all}
              emptyText="No Linux assets in this release."
            />
            {release.macos.all.length > 0 && (
              <>
                <div className="h-px bg-zinc-200/70 dark:bg-zinc-800/80" />
                <PlatformGroup
                  label="macOS"
                  icon={<AppleIcon className="h-3.5 w-3.5" />}
                  assets={release.macos.all}
                  emptyText=""
                />
              </>
            )}
          </div>

          <div className="mt-4 flex items-center justify-between border-t border-zinc-200/70 pt-3.5 font-mono text-[11px] text-zinc-500 dark:border-zinc-800/80 dark:text-zinc-400">
            <a
              href={release.releaseUrl}
              target="_blank"
              rel="noopener noreferrer"
              className="inline-flex items-center gap-1 transition-colors hover:text-zinc-950 dark:hover:text-zinc-100"
            >
              Release notes
              <ArrowUpRightIcon className="h-3 w-3" />
            </a>
            {release.checksumsUrl && (
              <a
                href={release.checksumsUrl}
                target="_blank"
                rel="noopener noreferrer"
                className="inline-flex items-center gap-1 transition-colors hover:text-zinc-950 dark:hover:text-zinc-100"
              >
                SHA-256 checksums
                <ArrowUpRightIcon className="h-3 w-3" />
              </a>
            )}
          </div>
        </div>
      )}
    </div>
  );
}

function PlatformGroup({
  label,
  icon,
  assets,
  emptyText,
}: {
  label: string;
  icon: React.ReactNode;
  assets: ReleaseAsset[];
  emptyText: string;
}) {
  return (
    <div>
      <div className="mb-2 flex items-center gap-2 font-medium text-zinc-900 dark:text-zinc-100">
        <span className="text-zinc-500 dark:text-zinc-400">{icon}</span>
        <span>{label}</span>
      </div>
      {assets.length === 0 ? (
        <p className="text-zinc-500 dark:text-zinc-400">{emptyText}</p>
      ) : (
        <ul className="space-y-1.5">
          {assets.map((item) => (
            <li key={item.name} className="flex items-center justify-between gap-3">
              <a
                href={item.url}
                download={item.name}
                className="truncate text-zinc-700 underline-offset-4 transition-colors hover:text-zinc-950 hover:underline dark:text-zinc-300 dark:hover:text-white"
              >
                {item.formatLabel}
              </a>
              <span className="shrink-0 font-mono text-[11px] text-zinc-400 dark:text-zinc-500">
                {formatBytes(item.size)}
              </span>
            </li>
          ))}
        </ul>
      )}
    </div>
  );
}
