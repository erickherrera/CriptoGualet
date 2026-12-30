import type { Metadata, Viewport } from "next";
import { Inter, JetBrains_Mono } from "next/font/google";
import "./globals.css";

const inter = Inter({
  subsets: ["latin"],
  variable: "--font-inter",
  display: "swap",
});

const jetbrainsMono = JetBrains_Mono({
  subsets: ["latin"],
  variable: "--font-jetbrains-mono",
  display: "swap",
});

export const metadata: Metadata = {
  title: "CriptoGualet — Non-Custodial Desktop Crypto Wallet",
  description:
    "A minimalist, open-source cryptocurrency wallet built with C++20 and Qt6. Secure local storage for Bitcoin, Ethereum, and Litecoin.",
  icons: {
    icon: "/icon-192.png",
    apple: "/icon-192.png",
  },
  openGraph: {
    title: "CriptoGualet",
    description:
      "Minimalist, non-custodial desktop wallet for Bitcoin, Ethereum, and Litecoin.",
    type: "website",
  },
};

export const viewport: Viewport = {
  themeColor: [
    { media: "(prefers-color-scheme: light)", color: "#fafafa" },
    { media: "(prefers-color-scheme: dark)", color: "#09090b" },
  ],
};

export default function RootLayout({
  children,
}: Readonly<{
  children: React.ReactNode;
}>) {
  return (
    <html lang="en" className={`${inter.variable} ${jetbrainsMono.variable}`}>
      <body className="min-h-screen bg-[#fafafa] text-zinc-950 selection:bg-zinc-950 selection:text-white dark:bg-[#09090b] dark:text-zinc-50 dark:selection:bg-white dark:selection:text-zinc-950">
        {children}
      </body>
    </html>
  );
}
