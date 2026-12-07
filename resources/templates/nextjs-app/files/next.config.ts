import type { NextConfig } from "next";

const nextConfig: NextConfig = {
  // Pages are prerendered, and only what reads request data (cookies, headers, uncached fetches) waits for a request.
  cacheComponents: true,
  partialPrefetching: true,
  // Tailwind CSS 4 compiled by Turbopack (no PostCSS config needed).
  turbopack: {
    rules: {
      "*.css": {
        loaders: ["@tailwindcss/turbopack"],
        as: "*.css",
      },
    },
  },
};

export default nextConfig;
