import { useSyncExternalStore } from "react";
import ja from "./ja.json";
import en from "./en.json";

export type Lang = "ja" | "en";

// Japanese is the source language: a key missing from English falls back to Japanese, then to the key itself.
const dictionaries: Record<Lang, Record<string, string>> = { ja, en };

let current: Lang = "ja";
const listeners = new Set<() => void>();

/** The language for an OS locale: Japanese when it starts with "ja", otherwise English. */
export function langFromLocale(locale: string | undefined | null): Lang {
  return (locale ?? "").toLowerCase().startsWith("ja") ? "ja" : "en";
}

export function detectLang(): Lang {
  return langFromLocale(typeof navigator === "undefined" ? undefined : navigator.language);
}

/** Switches the language of every screen. It does not save anything; the caller stores it in the settings. */
export function setLang(lang: Lang): void {
  if (lang === current) return;
  current = lang;
  if (typeof document !== "undefined") document.documentElement.lang = lang;
  listeners.forEach((l) => l());
}

export function getLang(): Lang {
  return current;
}

export function t(key: string, vars?: Record<string, string | number>): string {
  const text = dictionaries[current][key] ?? dictionaries.ja[key] ?? key;
  if (!vars) return text;
  return text.replace(/\{(\w+)\}/g, (whole, name: string) => (name in vars ? String(vars[name]) : whole));
}

function subscribe(listener: () => void): () => void {
  listeners.add(listener);
  return () => listeners.delete(listener);
}

/** The current language; the component renders again when it changes. */
export function useLang(): { lang: Lang; setLang: (lang: Lang) => void } {
  const lang = useSyncExternalStore(subscribe, getLang, () => "ja" as Lang);
  return { lang, setLang };
}
