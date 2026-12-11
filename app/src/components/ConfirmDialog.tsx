"use client";
import { useEffect, useRef } from "react";
import { t } from "../i18n";

type Props = {
  title: string;
  /** What will happen, in plain words; say what is erased and that it cannot be undone. */
  body: string;
  confirmLabel: string;
  onConfirm: () => void;
  onCancel: () => void;
};

/** A modal question. The safe answer (cancel) has the focus, and Escape means cancel. */
export default function ConfirmDialog({ title, body, confirmLabel, onConfirm, onCancel }: Props) {
  const cancelButton = useRef<HTMLButtonElement>(null);
  // The latest callback, so that a parent rendering again with a new function neither re-focuses Cancel nor re-binds the key.
  const cancelRef = useRef(onCancel);
  cancelRef.current = onCancel;
  // A fast double click on the danger button must confirm once.
  const answered = useRef(false);

  useEffect(() => {
    cancelButton.current?.focus();
    const onKey = (e: KeyboardEvent) => {
      if (e.key === "Escape") cancelRef.current();
    };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, []);

  const confirm = () => {
    if (answered.current) return;
    answered.current = true;
    onConfirm();
  };

  return (
    <div className="overlay" role="presentation">
      <div className="dialog" role="alertdialog" aria-modal="true" aria-labelledby="confirm-title" aria-describedby="confirm-body">
        <h2 id="confirm-title">{title}</h2>
        <p id="confirm-body">{body}</p>
        <div className="dialog-buttons">
          <button type="button" ref={cancelButton} onClick={onCancel}>
            {t("dialog.cancel")}
          </button>
          <button type="button" className="danger" onClick={confirm}>
            {confirmLabel}
          </button>
        </div>
      </div>
    </div>
  );
}
