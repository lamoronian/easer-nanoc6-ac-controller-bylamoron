"use client";
import RoomScreen from "../../screens/RoomScreen";
import { useApp } from "../../components/AppShell";
import { useLang } from "../../i18n";

export default function Page() {
  useLang(); // redraw this screen when the language changes
  const { conn } = useApp();
  return <RoomScreen conn={conn} />;
}
