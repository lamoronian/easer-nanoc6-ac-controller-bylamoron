"use client";
import AuthoringScreen from "../../screens/AuthoringScreen";
import { useApp } from "../../components/AppShell";
import { useLang } from "../../i18n";

export default function Page() {
  useLang(); // redraw this screen when the language changes
  const { conn } = useApp();
  return <AuthoringScreen conn={conn} />;
}
