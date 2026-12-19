import { StrictMode } from "react";
import { createRoot } from "react-dom/client";
import { App } from "./App";
import { MenuWindow } from "./tabs/MenuBuilder";
import { StoreProvider } from "./lib/store";
import { WsTransport, type Transport } from "./transport/client";
import { MockTransport } from "./transport/mock";
import { ToastProvider } from "./ui/Toast";
import "./styles.css";

// The DLL opens this page as http://127.0.0.1:<port>/?t=<key>. The key stays in
// the address bar so a reload keeps working; the server refuses the page and the
// socket without it. No key means demo mode with the built-in mock game.
const params = new URLSearchParams(location.search);
const key = params.get("t");
// ?view=menu is the pop-out menu window opened from the Menu Builder.
const popout = params.get("view") === "menu";
const transport: Transport = key
  ? new WsTransport(`${location.protocol === "https:" ? "wss" : "ws"}://${location.host}/ws?t=${encodeURIComponent(key)}`)
  : new MockTransport();

createRoot(document.getElementById("root")!).render(
  <StrictMode>
    <ToastProvider>
      <StoreProvider t={transport}>
        {popout ? <MenuWindow /> : <App />}
      </StoreProvider>
    </ToastProvider>
  </StrictMode>,
);
