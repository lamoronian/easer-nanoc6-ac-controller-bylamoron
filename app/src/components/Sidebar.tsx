"use client";
import ConnectionBar from "./ConnectionBar";
import LangSelect from "./LangSelect";
import { t } from "../i18n";
import type { Connection } from "../lib/hooks";
import { TABS, type Tab } from "../lib/tabs";

/** `locked` (while flashing) disables every nav item but the current one, and the connection controls. */
export default function Sidebar({ tab, onTab, conn, locked }: { tab: Tab; onTab: (t: Tab) => void; conn: Connection; locked: boolean }) {
  return (
    <aside className="sidebar">
      <div className="brand">{t("app.brand")}</div>
      <nav className="nav" role="tablist" aria-orientation="vertical" aria-label={t("tabs.label")}>
        {TABS.map((id) => (
          <button key={id} type="button" role="tab" aria-selected={tab === id} className={tab === id ? "active" : ""} onClick={() => onTab(id)} disabled={locked && tab !== id}>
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
