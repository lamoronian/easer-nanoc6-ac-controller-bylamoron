"use client";
import ConnectionBar from "./ConnectionBar";
import LangSelect from "./LangSelect";
import { t } from "../i18n";
import type { Connection } from "../lib/hooks";
import { usePathname, useRouter } from "next/navigation";
import { TABS, tabFromPath, tabPath } from "../lib/tabs";

/**
 * `locked` (while flashing) disables every nav item but the current one, and the connection controls.
 * Pages are changed with `replace`, so there is no history: the mouse "back" button cannot leave a page (or the lock).
 */
export default function Sidebar({ conn, locked }: { conn: Connection; locked: boolean }) {
  const tab = tabFromPath(usePathname());
  const router = useRouter();
  return (
    <aside className="sidebar">
      <div className="brand">{t("app.brand")}</div>
      <nav className="nav" role="tablist" aria-orientation="vertical" aria-label={t("tabs.label")}>
        {TABS.map((id) => (
          <button key={id} type="button" role="tab" aria-selected={tab === id} className={tab === id ? "active" : ""} onClick={() => router.replace(tabPath(id))} disabled={locked && tab !== id}>
            {t(`tab.${id}`)}
          </button>
        ))}
      </nav>
      <div className="sidebar-gap" />
      <hr className="sidebar-line" />
      <ConnectionBar conn={conn} locked={locked} />
      <LangSelect />
    </aside>
  );
}
