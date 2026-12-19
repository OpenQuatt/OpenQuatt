import { render } from "../core/render-scheduler.js";
import { setDevPanelOpen, setInterfacePanelOpen } from "../core/runtime.js";
import { state } from "../core/state.js";
import { invokeActionMap } from "../core/action-router.js";
import { registerMatrixVersionTap } from "./matrix-easter-egg.js";

const shellActionHandlers = {
  ...(__OQ_PREVIEW__ ? {
    "set-mock-boiler": (button) => {
      if (typeof window.__OQ_SET_MOCK_BOILER__ === "function") {
        window.__OQ_SET_MOCK_BOILER__(button.dataset.boilerMode || "off");
      }
    },
    "toggle-dev-panel": () => {
      setDevPanelOpen(!state.devPanelOpen);
      render();
    },
  } : {}),
  "toggle-interface-panel": () => {
    setInterfacePanelOpen(!state.interfacePanelOpen);
    render();
  },
  "matrix-version-tap": () => {
    registerMatrixVersionTap();
  },
};

export function handleShellAction(action, button) {
  return invokeActionMap(shellActionHandlers, action, button);
}
