export type PlatformOS = "windows" | "linux" | "macos" | "unknown";

export type LinuxPackageHint = "deb" | "rpm" | "tar.gz";

export interface DetectedPlatform {
  os: PlatformOS;
  label: string;
  arch: "x64" | "arm64" | null;
  linuxHint: LinuxPackageHint;
}

export interface NavigatorLike {
  userAgent?: string;
  platform?: string;
  userAgentData?: {
    platform?: string;
    mobile?: boolean;
    architecture?: string;
    getHighEntropyValues?: (
      hints: string[]
    ) => Promise<{ platform?: string; architecture?: string }>;
  };
}

const OS_LABELS: Record<PlatformOS, string> = {
  windows: "Windows",
  linux: "Linux",
  macos: "macOS",
  unknown: "your device",
};

function detectArch(rawArch: string, ua: string): "x64" | "arm64" | null {
  const arch = rawArch.toLowerCase();
  if (arch === "arm" || arch === "arm64" || arch === "aarch64") {
    return "arm64";
  }
  if (arch === "x86" || arch === "x86_64" || arch === "x64" || arch === "amd64") {
    return "x64";
  }
  if (/\b(arm64|aarch64|apple silicon)\b/i.test(ua)) {
    return "arm64";
  }
  if (/\b(x86_64|x64|win64|wow64|amd64)\b/i.test(ua)) {
    return "x64";
  }
  return null;
}

function detectLinuxHint(ua: string): LinuxPackageHint {
  if (/\b(fedora|rhel|red hat|centos|rocky|almalinux|opensuse|suse)\b/i.test(ua)) {
    return "rpm";
  }
  if (/\b(ubuntu|debian|mint|pop!?_os|kali|elementary|zorin|raspbian)\b/i.test(ua)) {
    return "deb";
  }
  return "deb";
}

function detectOSFromHints(
  hintPlatform: string,
  navPlatform: string,
  ua: string,
  isMobile: boolean
): PlatformOS {
  const lowerHint = hintPlatform.toLowerCase();
  const lowerNav = navPlatform.toLowerCase();
  const lowerUa = ua.toLowerCase();

  // Exclude mobile OSes before checking desktop substrings (Android UAs contain "Linux").
  if (
    isMobile ||
    lowerHint.includes("android") ||
    lowerHint.includes("ios") ||
    lowerUa.includes("android") ||
    lowerUa.includes("iphone") ||
    lowerUa.includes("ipad") ||
    lowerUa.includes("ipod") ||
    lowerHint.includes("chrome os") ||
    lowerUa.includes("cros")
  ) {
    return "unknown";
  }

  if (lowerHint.includes("win") || lowerNav.includes("win") || lowerUa.includes("windows")) {
    return "windows";
  }

  if (
    lowerHint.includes("mac") ||
    lowerNav.includes("mac") ||
    lowerUa.includes("macintosh") ||
    lowerUa.includes("mac os x")
  ) {
    return "macos";
  }

  if (
    lowerHint.includes("linux") ||
    lowerNav.includes("linux") ||
    lowerUa.includes("linux") ||
    lowerUa.includes("x11")
  ) {
    return "linux";
  }

  return "unknown";
}

export function detectPlatform(input?: NavigatorLike): DetectedPlatform {
  const nav: NavigatorLike =
    input ?? (typeof navigator !== "undefined" ? (navigator as NavigatorLike) : {});

  const ua = nav.userAgent ?? "";
  const navPlatform = nav.platform ?? "";
  const hintPlatform = nav.userAgentData?.platform ?? "";
  const hintArch = nav.userAgentData?.architecture ?? "";
  const isMobile = Boolean(nav.userAgentData?.mobile);

  const os = detectOSFromHints(hintPlatform, navPlatform, ua, isMobile);

  return {
    os,
    label: OS_LABELS[os],
    arch: detectArch(hintArch, ua),
    linuxHint: detectLinuxHint(ua),
  };
}

export async function detectPlatformAsync(): Promise<DetectedPlatform> {
  if (typeof navigator === "undefined") {
    return detectPlatform({});
  }

  const nav = navigator as NavigatorLike;
  const syncResult = detectPlatform(nav);

  if (typeof nav.userAgentData?.getHighEntropyValues !== "function") {
    return syncResult;
  }

  try {
    const entropy = await nav.userAgentData.getHighEntropyValues([
      "platform",
      "architecture",
    ]);
    return detectPlatform({
      userAgent: nav.userAgent,
      platform: nav.platform,
      userAgentData: {
        platform: entropy.platform ?? nav.userAgentData.platform,
        architecture: entropy.architecture ?? nav.userAgentData.architecture,
        mobile: nav.userAgentData.mobile,
      },
    });
  } catch {
    return syncResult;
  }
}
