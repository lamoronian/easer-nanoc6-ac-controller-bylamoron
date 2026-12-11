"use client";
import ModelScreen from "../../screens/ModelScreen";
import { useApp } from "../../components/AppShell";
import { useLang } from "../../i18n";

export default function Page() {
  useLang(); // redraw this screen when the language changes
  const { conn } = useApp();
  return <ModelScreen conn={conn} />;
}
