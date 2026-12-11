"use client";
import { usePathname } from "next/navigation";
import { createContext, useContext, useEffect, useLayoutEffect, useRef, useState, type ReactNode } from "react";
import Sidebar from "./Sidebar";
import { useLang } from "../i18n";
import { useConnection, useLogLines, type Connection, type KeyedLogLine } from "../lib/hooks";
import { isReloadKey } from "../lib/keys";

export type AppState = {
  conn: Connection;
  log: { lines: KeyedLogLine[]; clear: () => void };
  /** The flash screen reports a write in progress; the sidebar then locks every other page. */
  setFlashing: (busy: boolean) => void;
};

const AppContext = createContext<AppState | null>(null);

/** What every page shares. The layout never remounts this, so the connection, the port and the log outlive a page change. */
export function useApp(): AppState {
  const app = useContext(AppContext);
  if (!app) throw new Error("useApp must be used inside AppShell");
  return app;
}

export default function AppShell({ children }: { children: ReactNode }) {
  useLang(); // render the sidebar again when the language changes (each page calls useLang for itself)
  const conn = useConnection();
  const log = useLogLines();
  const [flashing, setFlashing] = useState(false);
  // The pages scroll inside .content, which outlives a page change; a new page starts at its top.
  const content = useRef<HTMLDivElement>(null);
  const pathname = usePathname();
  useLayoutEffect(() => {
    content.current?.scrollTo(0, 0);
  }, [pathname]);
  // A reload during a write would drop the lock while the write goes on, so the reload keys and the
  // context menu (which can offer Reload) are turned off until it ends.
  useEffect(() => {
    if (!flashing) return;
    const onKey = (e: KeyboardEvent) => {
      if (isReloadKey(e)) e.preventDefault();
    };
    const onMenu = (e: MouseEvent) => e.preventDefault();
    window.addEventListener("keydown", onKey, true);
    window.addEventListener("contextmenu", onMenu, true);
    return () => {
      window.removeEventListener("keydown", onKey, true);
      window.removeEventListener("contextmenu", onMenu, true);
    };
  }, [flashing]);
  return (
    <AppContext.Provider value={{ conn, log, setFlashing }}>
      <main className="shell">
        <Sidebar conn={conn} locked={flashing} />
        <div className="content" role="tabpanel" ref={content}>
          {children}
        </div>
      </main>
    </AppContext.Provider>
  );
}
