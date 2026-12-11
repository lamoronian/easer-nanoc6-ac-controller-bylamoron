export const TABS = ["intro", "flash", "model", "control", "room", "author", "log"] as const;
export type Tab = (typeof TABS)[number];

/** The page of a tab: intro is the root, the others are named after their id. */
export function tabPath(tab: Tab): string {
  return tab === "intro" ? "/" : `/${tab}`;
}

/** The tab of a page path. A trailing slash or ".html" is ignored; an unknown path is intro. */
export function tabFromPath(pathname: string | null): Tab {
  const name = (pathname ?? "").replace(/\.html$/, "").replace(/\/+$/, "").replace(/^\//, "");
  return (TABS as readonly string[]).includes(name) ? (name as Tab) : "intro";
}
