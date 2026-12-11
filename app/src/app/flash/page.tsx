"use client";
import FlashScreen from "../../screens/FlashScreen";
import { useApp } from "../../components/AppShell";
import { useLang } from "../../i18n";

export default function Page() {
  useLang(); // redraw this screen when the language changes
  const { conn, setFlashing } = useApp();
  return <FlashScreen conn={conn} onBusy={setFlashing} />;
}
