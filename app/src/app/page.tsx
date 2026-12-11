"use client";
import { useState } from "react";
import ScreenHeader from "../components/ScreenHeader";
import Sidebar from "../components/Sidebar";
import LogScreen from "../screens/LogScreen";
import ControlScreen from "../screens/ControlScreen";
import RoomScreen from "../screens/RoomScreen";
import ModelScreen from "../screens/ModelScreen";
import FlashScreen from "../screens/FlashScreen";
import WelcomeScreen from "../screens/WelcomeScreen";
import AuthoringScreen from "../screens/AuthoringScreen";
import { useLang } from "../i18n";
import { useConnection, useLogLines } from "../lib/hooks";
import type { Tab } from "../lib/tabs";

export default function Home() {
  useLang(); // render again when the language changes
  const [tab, setTab] = useState<Tab>("intro");
  const conn = useConnection();
  const log = useLogLines();
  const [flashing, setFlashing] = useState(false);
  const wide = tab === "log" || tab === "author";

  return (
    <main className="shell">
      <Sidebar tab={tab} onTab={setTab} conn={conn} locked={flashing} />
      <div className="content" role="tabpanel">
        <div className={wide ? "content-inner wide screen-enter" : "content-inner screen-enter"} key={tab}>
          <ScreenHeader tab={tab} />
          {tab === "intro" && <WelcomeScreen onGo={setTab} />}
          {tab === "flash" && <FlashScreen conn={conn} onBusy={setFlashing} />}
          {tab === "model" && <ModelScreen conn={conn} />}
          {tab === "control" && <ControlScreen conn={conn} />}
          {tab === "room" && <RoomScreen conn={conn} />}
          {tab === "author" && <AuthoringScreen conn={conn} />}
          {tab === "log" && <LogScreen lines={log.lines} onClear={log.clear} conn={conn} />}
        </div>
      </div>
    </main>
  );
}
