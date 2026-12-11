"use client";
import DeviceModel3D from "../components/DeviceModel3D";
import { useRouter } from "next/navigation";
import { t, useLang } from "../i18n";
import { tabPath } from "../lib/tabs";

export type WelcomeTarget = "flash" | "model" | "author" | "control";

// The order from the design (4.2): connect the Unit IR, flash, pick a model (or author one), register in Home, operate.
// Each step may offer buttons that jump to the screen where it is done.
const STEPS: { n: number; go: { tab: WelcomeTarget; labelKey: string }[] }[] = [
  { n: 1, go: [] },
  { n: 2, go: [{ tab: "flash", labelKey: "intro.go.flash" }] },
  {
    n: 3,
    go: [
      { tab: "model", labelKey: "intro.go.model" },
      { tab: "author", labelKey: "intro.go.author" },
    ],
  },
  { n: 4, go: [{ tab: "model", labelKey: "intro.go.register" }] },
  { n: 5, go: [{ tab: "control", labelKey: "intro.go.control" }] },
];

export default function WelcomeScreen() {
  useLang();
  const router = useRouter();
  // `replace`, not `push`: no history, so the mouse "back" button never changes the page.
  const onGo = (tab: WelcomeTarget) => router.replace(tabPath(tab));
  return (
    <div>
      <ol className="rows" aria-label={t("intro.heading")}>
        {STEPS.map((s) => (
          <li key={s.n} className="row">
            <span className="step-no">{s.n}</span>
            <div className="row-body">
              <span className="what">{t(`intro.step${s.n}`)}</span>
              {(s.go.length > 0 || s.n === 1) && (
                <div className="row-actions">
                  {s.go.map((g) => (
                    <button key={g.labelKey} type="button" onClick={() => onGo(g.tab)}>
                      {t(g.labelKey)}
                    </button>
                  ))}
                  {s.n === 1 && (
                    // Step 1 is done with the hands; the button leads to the 3D guide of where the cable goes.
                    <button type="button" onClick={() => document.getElementById("intro-3d-heading")?.scrollIntoView({ behavior: matchMedia("(prefers-reduced-motion: reduce)").matches ? "auto" : "smooth" })}>
                      {t("intro.go.look")}
                    </button>
                  )}
                </div>
              )}
            </div>
          </li>
        ))}
      </ol>
      <section className="section" aria-labelledby="intro-3d-heading">
        <h2 id="intro-3d-heading">{t("intro.3d.heading")}</h2>
        <DeviceModel3D highlight="grove" />
        <DeviceModel3D highlight="usb" />
      </section>
    </div>
  );
}
