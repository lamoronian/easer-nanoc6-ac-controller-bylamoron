/** A coloured dot and a short sentence for how something went (the dot is a mark, never the only carrier). */
export default function StatusLine({ children, bad = false, role, small = false }: { children: React.ReactNode; bad?: boolean; role?: "status" | "alert"; small?: boolean }) {
  return (
    <p className={small ? "status-line small" : "status-line"} role={role}>
      <span className={bad ? "status-dot bad" : "status-dot ok"} aria-hidden="true" />
      <span>{children}</span>
    </p>
  );
}
