"use client";
import ControlScreen from "../../screens/ControlScreen";
import { useApp } from "../../components/AppShell";
import { useLang } from "../../i18n";

export default function Page() {
  useLang(); // redraw this screen when the language changes
  const { conn } = useApp();
  return <ControlScreen conn={conn} />;
}
