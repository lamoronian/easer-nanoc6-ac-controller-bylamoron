export const TABS = ["intro", "flash", "model", "control", "room", "author", "log"] as const;
export type Tab = (typeof TABS)[number];
