import {
  FALLBACK_RELEASE,
  parseGitHubRelease,
  REPO_NAME,
  REPO_OWNER,
  type GitHubReleaseRaw,
  type ReleaseInfo,
} from "./release-utils";

const LATEST_RELEASE_API = `https://api.github.com/repos/${REPO_OWNER}/${REPO_NAME}/releases/latest`;

export async function getLatestRelease(): Promise<ReleaseInfo> {
  try {
    const res = await fetch(LATEST_RELEASE_API, {
      headers: {
        Accept: "application/vnd.github+json",
        "User-Agent": "CriptoGualet-Landing",
      },
      // Revalidate once per hour via Vercel ISR at zero extra runtime cost.
      next: { revalidate: 3600 },
    });

    if (!res.ok) {
      return FALLBACK_RELEASE;
    }

    const data = (await res.json()) as GitHubReleaseRaw;
    if (!data?.tag_name) {
      return FALLBACK_RELEASE;
    }

    return parseGitHubRelease(data);
  } catch {
    return FALLBACK_RELEASE;
  }
}
