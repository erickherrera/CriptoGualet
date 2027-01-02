import assert from "node:assert/strict";
import { detectPlatform } from "../src/lib/os-detect.ts";
import {
  FALLBACK_RELEASE,
  parseGitHubRelease,
  selectAssetForPlatform,
} from "../src/lib/release-utils.ts";

// Windows desktop (Client Hints)
{
  const result = detectPlatform({
    userAgent: "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36",
    platform: "Win32",
    userAgentData: { platform: "Windows", mobile: false, architecture: "x86" },
  });
  assert.equal(result.os, "windows");
  assert.equal(result.label, "Windows");
  assert.equal(result.arch, "x64");
  const asset = selectAssetForPlatform(FALLBACK_RELEASE, result);
  assert.equal(asset?.name, "CriptoGualet-1.0.0-win64.exe");
}

// macOS Apple Silicon (v1.0.8 includes signed & notarized arm64 drag-and-drop DMG)
{
  const result = detectPlatform({
    userAgent: "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15",
    platform: "MacIntel",
    userAgentData: { platform: "macOS", mobile: false, architecture: "arm" },
  });
  assert.equal(result.os, "macos");
  assert.equal(result.label, "macOS");
  assert.equal(result.arch, "arm64");
  const asset = selectAssetForPlatform(FALLBACK_RELEASE, result);
  assert.equal(asset?.name, "CriptoGualet-1.0.0-macOS-arm64.dmg");
}

// macOS automatically selects DMG when a future release publishes one
{
  const futureRelease = parseGitHubRelease({
    tag_name: "v1.1.0",
    html_url: "https://github.com/erickherrera/CriptoGualet/releases/tag/v1.1.0",
    assets: [
      {
        name: "CriptoGualet-1.1.0-macOS-arm64.dmg",
        browser_download_url: "https://example.com/CriptoGualet-1.1.0-macOS-arm64.dmg",
        size: 40_000_000,
      },
      {
        name: "CriptoGualet-1.1.0-macOS-x64.dmg",
        browser_download_url: "https://example.com/CriptoGualet-1.1.0-macOS-x64.dmg",
        size: 41_000_000,
      },
    ],
  });
  const armMac = detectPlatform({
    userAgentData: { platform: "macOS", architecture: "arm64", mobile: false },
  });
  assert.equal(
    selectAssetForPlatform(futureRelease, armMac)?.name,
    "CriptoGualet-1.1.0-macOS-arm64.dmg"
  );

  const intelMac = detectPlatform({
    userAgentData: { platform: "macOS", architecture: "x86", mobile: false },
  });
  assert.equal(
    selectAssetForPlatform(futureRelease, intelMac)?.name,
    "CriptoGualet-1.1.0-macOS-x64.dmg"
  );
}

// macOS always prefers .dmg over .zip even if .zip appears first
{
  const zipFirstRelease = parseGitHubRelease({
    tag_name: "v1.1.1",
    html_url: "https://github.com/erickherrera/CriptoGualet/releases/tag/v1.1.1",
    assets: [
      {
        name: "CriptoGualet-1.1.1-macOS-arm64.zip",
        browser_download_url: "https://example.com/CriptoGualet-1.1.1-macOS-arm64.zip",
        size: 60_000_000,
      },
      {
        name: "CriptoGualet-1.1.1-macOS-arm64.dmg",
        browser_download_url: "https://example.com/CriptoGualet-1.1.1-macOS-arm64.dmg",
        size: 60_000_000,
      },
    ],
  });
  const armMac = detectPlatform({
    userAgentData: { platform: "macOS", architecture: "arm64", mobile: false },
  });
  assert.equal(
    selectAssetForPlatform(zipFirstRelease, armMac)?.name,
    "CriptoGualet-1.1.1-macOS-arm64.dmg"
  );
}

// Linux Ubuntu/generic -> .deb
{
  const result = detectPlatform({
    userAgent: "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36",
    platform: "Linux x86_64",
  });
  assert.equal(result.os, "linux");
  assert.equal(result.linuxHint, "deb");
  assert.equal(
    selectAssetForPlatform(FALLBACK_RELEASE, result)?.name,
    "CriptoGualet-1.0.0-Linux.deb"
  );
}

// Linux Fedora -> .rpm
{
  const result = detectPlatform({
    userAgent: "Mozilla/5.0 (X11; Linux x86_64; rv:130.0) Gecko/20100101 Fedora/40 Firefox/130.0",
    platform: "Linux x86_64",
  });
  assert.equal(result.os, "linux");
  assert.equal(result.linuxHint, "rpm");
  assert.equal(
    selectAssetForPlatform(FALLBACK_RELEASE, result)?.name,
    "CriptoGualet-1.0.0-Linux.rpm"
  );
}

// Android must NOT be misclassified as desktop Linux
{
  const result = detectPlatform({
    userAgent: "Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 Mobile Safari/537.36",
    platform: "Linux armv81",
  });
  assert.equal(result.os, "unknown");
  assert.equal(selectAssetForPlatform(FALLBACK_RELEASE, result), null);
}

// iPhone must NOT be misclassified as macOS
{
  const result = detectPlatform({
    userAgent: "Mozilla/5.0 (iPhone; CPU iPhone OS 18_0 like Mac OS X) AppleWebKit/605.1.15",
    platform: "iPhone",
  });
  assert.equal(result.os, "unknown");
}

console.log("All OS detection and release selection checks passed.");
