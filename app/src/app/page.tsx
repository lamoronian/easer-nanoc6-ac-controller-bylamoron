"use client";
import WelcomeScreen from "../screens/WelcomeScreen";
import { useLang } from "../i18n";

export default function Page() {
  useLang(); // redraw this screen when the language changes
  return <WelcomeScreen />;
}
