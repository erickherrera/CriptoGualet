import type { DetectedPlatform } from "./os-detect";

export interface ReleaseAsset {
  name: string;
  url: string;
  size: number;
  contentType: string;
  formatLabel: string;
}

export interface ReleaseInfo {
  tagName: string;
  name: string;
  publishedAt: string;
  releaseUrl: string;
  windows: {
    primary: ReleaseAsset | null;
    portable: ReleaseAsset | null;
    all: ReleaseAsset[];
  };
  linux: {
    deb: ReleaseAsset | null;
    rpm: ReleaseAsset | null;
    tarGz: ReleaseAsset | null;
    appImage: ReleaseAsset | null;
    all: ReleaseAsset[];
  };
  macos: {
    primary: ReleaseAsset | null;
    all: ReleaseAsset[];
  };
  checksumsUrl: string | null;
  sbomUrl: string | null;
}

export interface GitHubReleaseAssetRaw {
  name: string;
  browser_download_url: string;
  size: number;
  content_type?: string;
}

export interface GitHubReleaseRaw {
  tag_name: string;
  name?: string | null;
  published_at?: string | null;
  html_url: string;
  assets?: GitHubReleaseAssetRaw[];
}

export const REPO_OWNER = "erickherrera";
export const REPO_NAME = "CriptoGualet";
export const REPO_URL = `https://github.com/${REPO_OWNER}/${REPO_NAME}`;
export const RELEASES_URL = `${REPO_URL}/releases`;

function formatLabelForFile(name: string): string {
  const lower = name.toLowerCase();
  if (lower.endsWith(".exe")) return ".exe installer";
  if (lower.endsWith(".msi")) return ".msi installer";
  if (lower.endsWith(".dmg")) return ".dmg image";
  if (lower.endsWith(".pkg")) return ".pkg installer";
  if (lower.endsWith(".appimage")) return ".AppImage";
  if (lower.endsWith(".deb")) return ".deb package";
  if (lower.endsWith(".rpm")) return ".rpm package";
  if (lower.endsWith(".tar.gz") || lower.endsWith(".tgz")) return ".tar.gz archive";
  if (lower.endsWith(".zip")) return ".zip portable";
  return name;
}

function toAsset(raw: GitHubReleaseAssetRaw): ReleaseAsset {
  return {
    name: raw.name,
    url: raw.browser_download_url,
    size: raw.size,
    contentType: raw.content_type ?? "application/octet-stream",
    formatLabel: formatLabelForFile(raw.name),
  };
}

function isMacName(lower: string): boolean {
  return (
    lower.endsWith(".dmg") ||
    lower.endsWith(".pkg") ||
    (/\b(mac|macos|osx|darwin)\b/.test(lower) &&
      (lower.endsWith(".zip") || lower.endsWith(".tar.gz") || lower.endsWith(".tgz")))
  );
}

function isWinName(lower: string): boolean {
  return (
    lower.endsWith(".exe") ||
    lower.endsWith(".msi") ||
    (/win(32|64|dows)?/.test(lower) && lower.endsWith(".zip"))
  );
}

function isLinuxName(lower: string): boolean {
  return (
    lower.endsWith(".deb") ||
    lower.endsWith(".rpm") ||
    lower.endsWith(".appimage") ||
    (lower.includes("linux") && (lower.endsWith(".tar.gz") || lower.endsWith(".tgz")))
  );
}

export function parseGitHubRelease(raw: GitHubReleaseRaw): ReleaseInfo {
  const assets = (raw.assets ?? []).map(toAsset);

  const windowsAll = assets.filter((a) => isWinName(a.name.toLowerCase()));
  const linuxAll = assets.filter((a) => isLinuxName(a.name.toLowerCase()));
  const macosAll = assets.filter((a) => isMacName(a.name.toLowerCase()));

  const winPrimary =
    windowsAll.find((a) => a.name.toLowerCase().endsWith(".exe")) ??
    windowsAll.find((a) => a.name.toLowerCase().endsWith(".msi")) ??
    windowsAll[0] ??
    null;

  const winPortable =
    windowsAll.find((a) => a.name.toLowerCase().endsWith(".zip")) ?? null;

  const linuxDeb =
    linuxAll.find((a) => a.name.toLowerCase().endsWith(".deb")) ?? null;
  const linuxRpm =
    linuxAll.find((a) => a.name.toLowerCase().endsWith(".rpm")) ?? null;
  const linuxTarGz =
    linuxAll.find(
      (a) =>
        a.name.toLowerCase().endsWith(".tar.gz") ||
        a.name.toLowerCase().endsWith(".tgz")
    ) ?? null;
  const linuxAppImage =
    linuxAll.find((a) => a.name.toLowerCase().endsWith(".appimage")) ?? null;

  const macPrimary =
    macosAll.find((a) => a.name.toLowerCase().endsWith(".dmg")) ??
    macosAll.find((a) => a.name.toLowerCase().endsWith(".pkg")) ??
    macosAll[0] ??
    null;

  const checksums =
    assets.find((a) => /checksum|sha256/i.test(a.name))?.url ?? null;
  const sbom =
    assets.find((a) => /sbom|spdx/i.test(a.name))?.url ?? null;

  return {
    tagName: raw.tag_name,
    name: raw.name || raw.tag_name,
    publishedAt: raw.published_at || "",
    releaseUrl: raw.html_url || RELEASES_URL,
    windows: {
      primary: winPrimary,
      portable: winPortable,
      all: windowsAll,
    },
    linux: {
      deb: linuxDeb,
      rpm: linuxRpm,
      tarGz: linuxTarGz,
      appImage: linuxAppImage,
      all: linuxAll,
    },
    macos: {
      primary: macPrimary,
      all: macosAll,
    },
    checksumsUrl: checksums,
    sbomUrl: sbom,
  };
}

export function selectAssetForPlatform(
  release: ReleaseInfo,
  detected: DetectedPlatform
): ReleaseAsset | null {
  switch (detected.os) {
    case "windows":
      return release.windows.primary;
    case "linux":
      if (detected.linuxHint === "rpm" && release.linux.rpm) {
        return release.linux.rpm;
      }
      return (
        release.linux.appImage ??
        release.linux.deb ??
        release.linux.rpm ??
        release.linux.tarGz ??
        release.linux.all[0] ??
        null
      );
    case "macos": {
      const macDmgs = release.macos.all.filter((a) =>
        a.name.toLowerCase().endsWith(".dmg")
      );
      const candidates = macDmgs.length > 0 ? macDmgs : release.macos.all;
      if (detected.arch === "arm64") {
        const armAsset = candidates.find((a) =>
          /arm64|aarch64|apple/i.test(a.name)
        );
        if (armAsset) return armAsset;
      }
      if (detected.arch === "x64") {
        const intelAsset = candidates.find((a) =>
          /x64|x86_64|intel|amd64/i.test(a.name)
        );
        if (intelAsset) return intelAsset;
      }
      return release.macos.primary;
    }
    case "unknown":
    default:
      return null;
  }
}

export function formatBytes(bytes: number): string {
  if (!Number.isFinite(bytes) || bytes <= 0) return "";
  const mb = bytes / (1024 * 1024);
  if (mb >= 1) return `${mb.toFixed(1)} MB`;
  const kb = bytes / 1024;
  return `${Math.round(kb)} KB`;
}

// Verified snapshot from GitHub release v1.0.3 so static builds stay accurate
// even if the GitHub API is unreachable or rate-limited.
export const FALLBACK_RELEASE: ReleaseInfo = parseGitHubRelease({
  tag_name: "v1.0.3",
  name: "v1.0.3",
  published_at: "2026-12-31T20:08:11Z",
  html_url: "https://github.com/erickherrera/CriptoGualet/releases/tag/v1.0.3",
  assets: [
    {
      name: "CriptoGualet-1.0.0-win64.exe",
      browser_download_url:
        "https://github.com/erickherrera/CriptoGualet/releases/download/v1.0.3/CriptoGualet-1.0.0-win64.exe",
      size: 56579361,
      content_type: "application/x-msdos-program",
    },
    {
      name: "CriptoGualet-1.0.0-win64.zip",
      browser_download_url:
        "https://github.com/erickherrera/CriptoGualet/releases/download/v1.0.3/CriptoGualet-1.0.0-win64.zip",
      size: 67227235,
      content_type: "application/zip",
    },
    {
      name: "CriptoGualet-1.0.0-Linux.deb",
      browser_download_url:
        "https://github.com/erickherrera/CriptoGualet/releases/download/v1.0.3/CriptoGualet-1.0.0-Linux.deb",
      size: 32664296,
      content_type: "application/x-debian-package",
    },
    {
      name: "CriptoGualet-1.0.0-Linux.rpm",
      browser_download_url:
        "https://github.com/erickherrera/CriptoGualet/releases/download/v1.0.3/CriptoGualet-1.0.0-Linux.rpm",
      size: 32511961,
      content_type: "application/x-redhat-package-manager",
    },
    {
      name: "CriptoGualet-1.0.0-Linux.tar.gz",
      browser_download_url:
        "https://github.com/erickherrera/CriptoGualet/releases/download/v1.0.3/CriptoGualet-1.0.0-Linux.tar.gz",
      size: 32657031,
      content_type: "application/gzip",
    },
    {
      name: "CriptoGualet-1.0.0-macOS-arm64.dmg",
      browser_download_url:
        "https://github.com/erickherrera/CriptoGualet/releases/download/v1.0.3/CriptoGualet-1.0.0-macOS-arm64.dmg",
      size: 60091628,
      content_type: "application/x-apple-diskimage",
    },
    {
      name: "CriptoGualet-1.0.0-macOS-arm64.zip",
      browser_download_url:
        "https://github.com/erickherrera/CriptoGualet/releases/download/v1.0.3/CriptoGualet-1.0.0-macOS-arm64.zip",
      size: 60113179,
      content_type: "application/zip",
    },
    {
      name: "checksums.txt",
      browser_download_url:
        "https://github.com/erickherrera/CriptoGualet/releases/download/v1.0.3/checksums.txt",
      size: 1082,
      content_type: "text/plain",
    },
    {
      name: "sbom.spdx.json",
      browser_download_url:
        "https://github.com/erickherrera/CriptoGualet/releases/download/v1.0.3/sbom.spdx.json",
      size: 10233,
      content_type: "application/json",
    },
  ],
});
