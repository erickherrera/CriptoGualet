# CriptoGualet Landing Page

Minimalist Next.js landing page for [CriptoGualet](https://github.com/erickherrera/CriptoGualet) with a single OS-aware download button that detects **Windows**, **Linux**, and **macOS** visitors and serves the matching installer from the latest GitHub Release.

## Features

- **Single dynamic download button** — detects Windows, Linux (`.deb` / `.rpm` hint), and macOS via Client Hints (`navigator.userAgentData`) with User-Agent fallback while avoiding mobile misclassification.
- **Live GitHub Release sync** — fetches `/releases/latest` with Next.js ISR (`revalidate: 3600`), so publishing a new GitHub tag automatically updates download links, version label, and file sizes at zero cost.
- **Automatic macOS support** — currently displays an honest coming-soon status for `v1.0.2` (since no macOS binary is attached yet) and switches automatically to a direct download as soon as a `.dmg`, `.pkg`, or `macos`/`darwin` archive is uploaded to a release.
- **Minimalist light & dark theme** — follows system color preference using CriptoGualet's Zinc palette and monochrome `CG` monogram.
- **Zero-cost static/ISR hosting** — ready for Vercel's free Hobby plan.

## Local Development

```bash
cd website
npm install
npm run dev
```

Run checks:

```bash
npm run typecheck
npm run test:os
npm run build
```

## Deploy Free on Vercel

### Option A: GitHub Integration (Recommended)

1. Push this repository to GitHub.
2. Go to [vercel.com/new](https://vercel.com/new) and import `erickherrera/CriptoGualet`.
3. Set **Root Directory** to `website`.
4. Leave Framework Preset as **Next.js** (auto-detected) and click **Deploy**.

Every push to `master` will automatically redeploy the landing page, and new GitHub Releases are picked up hourly via ISR.

### Option B: Vercel CLI

```bash
npm i -g vercel
cd website
vercel --prod
```

## Note on macOS Releases

Once `.github/workflows/release.yml` uploads macOS binaries (for example `CriptoGualet-1.x.x-macOS-arm64.dmg` or `CriptoGualet-1.x.x-macOS-x64.dmg`), the landing page automatically recognizes them and routes Apple Silicon vs. Intel visitors to the matching download—no website code changes required.
