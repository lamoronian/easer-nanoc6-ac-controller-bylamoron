import type { NextConfig } from "next";

// The pages are exported as static files and served by Tauri from the app binary.
const config: NextConfig = {
  output: "export",
  images: { unoptimized: true },
};

export default config;
