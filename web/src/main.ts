import "./styles/index.css";
import { ApiClient } from "./api/client.ts";
import { BuildWatch } from "./app/build.ts";
import { CHILDREN_PAGE, Controller, DEFAULT_TIMING, type HashHistory } from "./app/controller.ts";
import { Canvas2DRenderer } from "./render/canvas2d.ts";
import { initialState } from "./state/app-state.ts";
import { colourFromUrl, forgetToken, joinTreeHash, loadToken, sheetFromHash, splitTreeHash, withColour, withoutToken } from "./state/location.ts";
import { createStore } from "./state/store.ts";
import { trackTimeLeft } from "./state/timeleft.ts";
import { readThemeInputs, resolveScheme, themeFromUrl, type Scheme, type ThemeChoice } from "./theme/inputs.ts";
import { mountChildList } from "./views/childlist.ts";
import { mountEdition } from "./views/edition.ts";
import { mountCommands } from "./views/commands.ts";
import { mountDeleteLog } from "./views/deletelog.ts";
import { byId } from "./views/dom.ts";
import { mountDriveReview } from "./views/drivereview.ts";
import { fillIcons } from "./views/icons.ts";
import { bindKeys, isMac } from "./views/keys.ts";
import { mountLegend } from "./views/legend.ts";
import { mountLocator } from "./views/locator.ts";
import { mountMap } from "./views/mapview.ts";
import { mountShapeMap } from "./views/shapemap.ts";
import { mountLiveMap } from "./views/livemap.ts";
import { FogBackground } from "./render/fogbg.ts";
import { NodeSizes } from "./views/nodesizes.ts";
import { mountStepPlate } from "./views/stepplate.ts";
import { mountMenu } from "./views/menu.ts";
import { mountPlace } from "./views/place.ts";
import { mountScreen } from "./views/screen.ts";
import { mountTitleBlock } from "./views/titleblock.ts";
import { mountShell } from "./views/shell.ts";
import { mountScanLine } from "./views/scanline.ts";
import { mountScanAccess } from "./views/scanaccess.ts";
import { mountMatches } from "./views/matches.ts";
import { mountRail, mountSheetSwitch } from "./views/rail.ts";
import { mountSetList } from "./views/setlist.ts";
import { mountWhatIs } from "./views/whatis.ts";
import { mountStatusBar } from "./views/statusbar.ts";
import { mountFreeSpace } from "./views/freespace.ts";
import { mountToolbar } from "./views/toolbar.ts";
import { mountPanelFit } from "./views/panelfit.ts";
import { mountHostDialog } from "./views/hostdialog.ts";
import { mountHome } from "./views/home.ts";
import { mountHostSheet, mountHostTag } from "./views/hostsheet.ts";

/** The tree of this page: a host tree with `#@<id>/…`, else the local tree. A change of tree loads the page again. */
const pageTree = splitTreeHash(location.hash).tree;

/** The controller sees the hash of the folder and the sheet; the address keeps the tree in front of it. */
const browserHistory: HashHistory = {
  hash: () => splitTreeHash(location.hash).rest,
  push: (hash) => history.pushState(null, "", location.pathname + location.search + joinTreeHash(pageTree, hash)),
  replace: (hash) => history.replaceState(null, "", location.pathname + location.search + joinTreeHash(pageTree, hash)),
};

/** Another tree (or this one again) in a new page: nothing of this tree stays. Back in the browser comes back here. */
function goToTree(tree: string | null): void {
  if (tree !== pageTree) history.pushState(null, "", location.pathname + location.search + joinTreeHash(tree, ""));
  location.reload();
}

type SimpleStorage = Pick<Storage, "getItem" | "setItem" | "removeItem">;
const noStorage: SimpleStorage = { getItem: () => null, setItem: () => undefined, removeItem: () => undefined };

function storageOf(get: () => Storage): SimpleStorage {
  try {
    const storage = get();
    return {
      getItem: (k) => {
        try {
          return storage.getItem(k);
        } catch {
          return null;
        }
      },
      setItem: (k, v) => {
        try {
          storage.setItem(k, v);
        } catch {
          // A full or blocked storage cannot preserve state across reloads.
        }
      },
      removeItem: (k) => {
        try {
          storage.removeItem(k);
        } catch {
          // Access can be revoked while the page is open.
        }
      },
    };
  } catch {
    return noStorage;
  }
}

const LABELS_KEY = "maior.labels";

function main(): void {
  const session = storageOf(() => window.sessionStorage);
  const local = storageOf(() => window.localStorage);
  const url = new URL(location.href);
  const token = loadToken(url, session);
  // The token leaves the address bar (and so the browser history) before anything else runs.
  if (url.hash.startsWith("#token=") || url.searchParams.has("token")) history.replaceState(null, "", withoutToken(url));

  const root = document.documentElement;
  const dark = matchMedia("(prefers-color-scheme: dark)");
  let choice: ThemeChoice = themeFromUrl(url) ?? "auto";
  const applyScheme = (): Scheme => {
    const scheme = resolveScheme(choice, dark.matches);
    root.dataset.scheme = scheme;
    return scheme;
  };
  const scheme = applyScheme();
  const store = createStore({
    ...initialState(scheme, choice),
    debug: url.searchParams.get("debug") === "1",
    colour: colourFromUrl(url),
    labels: local.getItem(LABELS_KEY) !== "0",
    sheet: sheetFromHash(location.hash),
    tree: pageTree,
  });
  // First among the listeners: the views read the time left of the status in the same round.
  trackTimeLeft(store);
  const api = new ApiClient({ token: token ?? "", tree: pageTree });
  const build = new BuildWatch(session, () => location.reload());
  const controller = new Controller(api, store, browserHistory, DEFAULT_TIMING, undefined, build, goToTree, session);
  const applyTheme = () => {
    const next = applyScheme();
    const style = getComputedStyle(root);
    controller.setTheme(next, readThemeInputs((name) => style.getPropertyValue(name), next));
  };
  // The choice goes into the address, so a reload keeps it; `?theme=dark` works the same way.
  const toggleTheme = () => {
    choice = store.get().palette.scheme === "dark" ? "light" : "dark";
    const now = new URL(location.href);
    now.searchParams.set("theme", choice);
    history.replaceState(history.state, "", now);
    controller.setThemeChoice(choice);
    applyTheme();
  };
  applyTheme();
  dark.addEventListener("change", applyTheme);
  const mac = isMac();

  const page = document.body;
  const screen = byId(page, "screen");
  fillIcons(page);
  mountScreen(screen, store, controller);
  const clearRoute = () => {
    if (location.hash && !location.hash.startsWith("#token=")) history.replaceState(null, "", location.pathname + location.search);
  };
  // A fresh startup URL pasted into this tab can be a same-document navigation.
  window.addEventListener("hashchange", () => {
    if (location.hash.startsWith("#token=")) location.reload();
    else if (store.get().phase === "no-token") clearRoute();
  });
  api.session.addEventListener("abort", () => {
    if (api.replaced) {
      // Reconnect as a fresh tab, never repeat the action that discovered the restart.
      location.reload();
      return;
    }
    forgetToken(session);
    clearRoute();
    document.title = "Atlas Maior";
    Reflect.deleteProperty(window, "maiorRenderer");
    Reflect.deleteProperty(window, "maiorLive");
    // Hidden views can still hold paths in labels, input values, titles and canvas pixels.
    page.replaceChildren(screen);
    screen.inert = false;
    screen.setAttribute("role", "main");
    screen.tabIndex = -1;
    screen.focus({ preventScroll: true });
  }, { once: true });
  if (!token) {
    api.expire();
    return;
  }

  // Apply the sheet attributes before map subscriptions measure the new viewport.
  mountShell(
    {
      app: byId(page, "app"),
      body: byId(page, "body"),
      panel: byId(page, "panel"),
      edge: byId(page, "panel-edge"),
      grabber: byId(page, "grabber"),
      sheetHead: byId(page, "sheet-head"),
    },
    store,
    controller,
    local,
  );
  mountToolbar(
    {
      up: byId<HTMLButtonElement>(page, "up"),
      root: byId<HTMLButtonElement>(page, "scan-root"),
      review: byId<HTMLButtonElement>(page, "review-marks"),
      rescan: byId<HTMLButtonElement>(page, "rescan"),
      commands: byId<HTMLButtonElement>(page, "commands"),
      panel: byId<HTMLButtonElement>(page, "panel-toggle"),
      more: byId<HTMLButtonElement>(page, "more"),
    },
    store,
    controller,
    mac,
  );
  mountRail(byId(page, "rail"), store, controller, toggleTheme, mac);
  byId(page, "panel-close").addEventListener("click", () => controller.setPanelOpen(false));
  const sizes = new NodeSizes((id) => controller.nodeInfo(id));
  mountLocator(byId(page, "path"), store, controller, sizes);
  const map = byId(page, "map");
  const renderer = new Canvas2DRenderer();
  // Debug mode: the renderer is reachable from the console, to check the marks of the map.
  if (store.get().debug) Object.assign(window, { maiorRenderer: renderer });
  mountMap(map, renderer, store, controller);
  mountStepPlate(renderer, store, controller, sizes);
  mountShapeMap(map, new Canvas2DRenderer(), store);
  const fog = new FogBackground();
  const liveStats = mountLiveMap(
    map,
    renderer.element,
    fog,
    new Canvas2DRenderer(),
    store,
    (id, w, h) => controller.scanFolder(id, w, h),
    () => {
      controller.select(null);
      controller.clearHover();
      controller.setCommandsOpen(false);
    },
  );
  if (store.get().debug) Object.assign(window, { maiorLive: { stats: liveStats, fog } });
  const access = mountScanAccess(byId<HTMLButtonElement>(page, "scan-access"), byId(page, "access-root"), store, controller);
  mountTitleBlock(map, byId(page, "app"), store, controller, access);
  mountHostSheet(map, store, controller);
  mountHostTag(byId(page, "path-host"), store);
  mountChildList(
    {
      title: byId(page, "list-title"),
      summary: byId(page, "list-summary"),
      list: byId(page, "list"),
      more: byId<HTMLButtonElement>(page, "list-more"),
      labels: () => renderer.mapLabels(),
      surface: renderer.element,
    },
    store,
    controller,
    CHILDREN_PAGE,
    mac,
  );
  mountPlace(byId(page, "place"), store, controller, mac);
  mountDeleteLog(byId(page, "delete-log"), store);
  mountDriveReview(byId(page, "drive-review-root"), store, controller);
  mountWhatIs(byId(page, "whatis"), store, controller);
  const panelBody = page.querySelector<HTMLElement>(".panel-body");
  if (panelBody) mountPanelFit(panelBody, [byId(page, "place")]);
  mountLegend(
    {
      mode: byId(page, "key-mode"),
      classes: byId(page, "key-classes"),
      signs: byId(page, "key-signs"),
      scale: byId(page, "key-scale"),
      band: byId(page, "legend"),
      footer: byId(page, "status"),
      names: byId<HTMLButtonElement>(page, "names"),
    },
    store,
    controller,
  );
  mountFreeSpace(byId(page, "status-free"), store, byId(page, "sheet-head"));
  mountStatusBar(
    {
      scan: byId(page, "status-scan"),
      map: byId(page, "status-map"),
      message: byId(page, "status-message"),
      bar: byId(page, "status"),
      sheet: byId(page, "sheet-status"),
    },
    store,
    () => controller.runNotice(),
  );
  mountScanLine(byId(page, "scan-line"), store);
  mountEdition(byId(page, "edition"), store, controller);
  mountMenu(byId(page, "menu"), store, controller, mac, toggleTheme);
  mountCommands(byId(page, "commands-root"), store, controller, toggleTheme, mac, () => renderer.mapLabels());
  mountSheetSwitch(byId(page, "sheet-switch"), store, controller, mac);
  mountSetList(byId(page, "review-root"), store, controller);
  mountMatches(byId(page, "matches-root"), store, controller);
  mountHostDialog(byId(page, "host-root"), store, controller);
  mountHome(page, store, controller, api.session);
  bindKeys(window, store, controller, toggleTheme, mac);

  store.subscribe((state, prev) => {
    if (state.phase === "no-token") return;
    if (state.labels !== prev.labels) local.setItem(LABELS_KEY, state.labels ? "1" : "0");
    // Like the theme, the colour mode lives in the address, so a reload and a shared link keep it.
    if (state.colour !== prev.colour) history.replaceState(history.state, "", withColour(new URL(location.href), state.colour));
  });
  // Back or forward to another tree loads that tree's page.
  window.addEventListener("popstate", () => {
    if (location.hash.startsWith("#token=")) return;
    if (store.get().phase === "no-token") return clearRoute();
    if (splitTreeHash(location.hash).tree !== pageTree) location.reload();
    else void controller.historyChanged();
  });
  // A hidden tab polls slowly (the browser throttles its timers): ask at once when it comes back.
  document.addEventListener("visibilitychange", () => {
    if (document.visibilityState === "visible") void controller.poll();
  });
  window.addEventListener("focus", () => void controller.poll());
  void controller.start();
  if (pageTree !== null) void controller.hosts.loadSources();
}

main();
