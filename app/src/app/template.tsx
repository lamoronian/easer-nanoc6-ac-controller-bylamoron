"use client";
import { usePathname } from "next/navigation";
import type { ReactNode } from "react";
import ScreenHeader from "../components/ScreenHeader";
import { useLang } from "../i18n";
import { tabFromPath } from "../lib/tabs";

// Next.js makes this again on every page change, so the enter animation plays each time.
export default function Template({ children }: { children: ReactNode }) {
  useLang();
  const tab = tabFromPath(usePathname());
  const wide = tab === "log" || tab === "author";
  return (
    <div className={wide ? "content-inner wide screen-enter" : "content-inner screen-enter"}>
      <ScreenHeader tab={tab} />
      {children}
    </div>
  );
}
