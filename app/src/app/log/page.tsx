"use client";
import LogScreen from "../../screens/LogScreen";
import { useApp } from "../../components/AppShell";
import { useLang } from "../../i18n";

export default function Page() {
  useLang(); // redraw this screen when the language changes
  const { conn, log } = useApp();
  return <LogScreen lines={log.lines} onClear={log.clear} conn={conn} />;
}
