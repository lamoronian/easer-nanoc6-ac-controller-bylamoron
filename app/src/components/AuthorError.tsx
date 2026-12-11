"use client";
import type { AuthorErr } from "../lib/authoring";
import { t } from "../i18n";
import StatusLine from "./author/StatusLine";

/** An error of the definition maker: the dictionary's sentence, then the technical detail in small print. */
export default function AuthorError({ error }: { error: AuthorErr | null }) {
  if (!error) return null;
  return (
    <StatusLine bad role="alert">
      {error.text}
      {error.detail && <span className="muted small">{t("author.err.detail", { detail: error.detail })}</span>}
    </StatusLine>
  );
}
