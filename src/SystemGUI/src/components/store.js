import { El } from "@frameable/el";
import { encodeSection, parseConfig } from "./configini.mjs";

const configPath = "/api/Config.ini";
const contentType = { "Content-Type": "text/plain; charset=utf-8" };

const eraseBrPath = "/api/Config/EraseBr.json";
let instance;

export class GaTasStore {
  #configurationDownload;
  #configurationRequest = Promise.resolve();

  availableHardware = [{ name: "-", hardware: "-" }, { name: "GATAS Custom", hardware: "PICO_2RADIO" }, { name: "GATAS Pulse", hardware: "WAVESHARE_LITE" }, { name: "GATAS Dual LR2021", hardware: "GATAS_DUAL_LR2021" }];

  constructor() {
    if (instance) {
      throw new Error("New instance cannot be created!!");
    }

    // Polyfill for older iphones where AbortSignal.timeout is not available
    if (!AbortSignal.timeout) {
      AbortSignal.timeout = function (ms) {
        const controller = new AbortController();
        setTimeout(() => controller.abort(), ms);
        return controller.signal;
      };
    }

    instance = this;

    this.state = El.observable({
      page: "", // Default startup page
      currentModule: "",
      connected: false,
      debug: false,
      aircraftId: "",
      aircraftsObj: {},
      aircrafts: [],
      numberOfAircrafts: 0,
      configModified: false,
      configurationEditorOpen: false,
      hardware: {},
      hardwareName: "",
      gatasId: ""
    });
  }

  /**
   * Update store aircraft array
   *
   */
  _updateAircraftArray() {
    this.state.aircrafts.length = 0;
    for (var prop in this.state.aircraftsObj) {
      this.state.aircrafts.push({
        name: prop,
        ...this.state.aircraftsObj[prop],
      });
    }
    this.state.numberOfAircrafts = this.state.aircrafts.length;
  }

  /**
   * Initialize the store
   *
   * @returns
   */
  async init() {
    const file = parseConfig(await this.downloadConfig());
    const status = await this.getSection("status");
    this.state.debug = status.debug === true;
    this.state.gatasId = (status.gatasId ?? 0).toString(16).toUpperCase();
    this.state.configModified = status.dirty === true;
    this.state.aircraftId = file.config?.aircraftId ?? "";
    this.state.hardware = file.hardware ?? {};
    this.state.hardwareName = this.availableHardware.find(d => d.hardware === this.state.hardware.type)?.name;
    this.state.aircraftsObj = Object.fromEntries(
      Object.entries(file).filter(([name]) => name.startsWith("aircraft."))
        .map(([name, fields]) => [name.slice("aircraft.".length), fields])
    );
    this._updateAircraftArray();
  }

  downloadConfig() {
    // Startup and the editor can request the same INI before its body has arrived.
    this.#configurationDownload ??= this.fetch(configPath).finally(() => {
      this.#configurationDownload = undefined;
    });
    return this.#configurationDownload;
  }

  async uploadConfig(text) {
    await this.fetch(configPath, { method: "POST", headers: contentType, body: text });
    return this.init();
  }

  async getSection(name) {
    const text = await this.fetch(`/api/Config/${encodeURIComponent(name)}.ini`);
    return parseConfig(text)[name] ?? {};
  }

  updateSection(name, data) {
    return this.fetch(`/api/Config/${encodeURIComponent(name)}.ini`, {
      method: "POST",
      headers: contentType,
      body: encodeSection(name, data),
    });
  }

  async deleteAircraft(aircraftId) {
    if (aircraftId === this.state.aircraftId) {
      const replacement = this.state.aircrafts.find(aircraft => aircraft.name !== aircraftId);
      await this.setDefaultAirCraftId(replacement?.name ?? "");
    }
    await this.fetch(`/api/Config/${encodeURIComponent(`aircraft.${aircraftId}`)}.ini`, {
      method: "POST",
      headers: { ...contentType, "X-Method": "DELETE" },
      body: "delete",
    });
    delete this.state.aircraftsObj[aircraftId];
    this._updateAircraftArray();
  }

  async updateAircraft(aircraft) {
    await this.updateSection(`aircraft.${aircraft.callSign}`, {
      ...this.state.aircraftsObj[aircraft.callSign],
      ...aircraft,
    });
    this.state.aircraftsObj[aircraft.callSign] = { ...this.state.aircraftsObj[aircraft.callSign], ...aircraft };
    this._updateAircraftArray();
    if (!this.state.aircraftId) {
      await this.setDefaultAirCraftId(aircraft.callSign);
    }
  }

  async updateHardware(typeIdx) {
    const { hardware: type, name } = this.availableHardware[typeIdx];
    await this.updateSection("hardware", { ...this.state.hardware, type });
    this.state.hardware.type = type;
    this.state.hardwareName = name;
  }

  async setDefaultAirCraftId(aircraftId) {
    const data = await this.getSection("config");
    await this.updateSection("config", { ...data, aircraftId });
    this.state.aircraftId = aircraftId;
  }

  async getModuleData(moduleName) {
    if (moduleName === "modules") {
      return (await this.getSection("Modules")).modules ?? [];
    }
    return this.getSection(moduleName);
  }

  updateModuleData(moduleName, data) {
    return moduleName === "modules" ? this.updateSection("Modules", { modules: data }) : this.updateSection(moduleName, data);
  }

  storeInBRModuleData() {
    return store.fetch(`/api/Config/SaveBr.json`, {
      method: "POST",
      body: {},
    });
  }

  async eraseBr() {
    const data = await this.fetch(eraseBrPath, {
      method: "POST",
      body: "{}",
    });
    if (data.error) {
      throw new Error("The device could not erase its configuration.");
    }
    this.state.configModified = false;
  }

  restart() {
    return store.fetch(`/api/Config/Restart.json`, {
      method: "POST",
      body: {},
    });
  }

  usbBoot() {
    return store.fetch(`/api/Config/UsbBoot.json`, {
      method: "POST",
      body: {},
    });
  }

  startAp() {
    return store.fetch(`/api/WifiService/startAp.json`, {
      method: "POST",
      body: {},
    });
  }

  /**
   * Fetch operation with default handler
   *
   * @param {} path
   * @param {*} requestOptions
   * @returns
   */
  fetch(path, requestOptions) {
    if (path === configPath || (path.startsWith("/api/Config/") && path.endsWith(".ini"))) {
      // The device serves INI through one shared response buffer.
      const request = this.#configurationRequest.then(() => this.#fetch(path, requestOptions, true));
      this.#configurationRequest = request.catch(() => {});
      return request;
    }
    return this.#fetch(path, requestOptions);
  }

  #fetch(path, requestOptions, configurationRequest = false) {
    const send = () => fetch(path, {
      ...requestOptions,
      signal: AbortSignal.timeout(5500),
    });
    const method = requestOptions?.method ?? "GET";
    return send()
      .then(async (response) => {
        if (configurationRequest && method === "GET" && response.status === 429) {
          const retryAfter = Number(response.headers.get("Retry-After") ?? 1);
          const delay = Number.isFinite(retryAfter) && retryAfter >= 0 ? Math.min(retryAfter, 2) : 1;
          await response.text();
          await new Promise((resolve) => setTimeout(resolve, delay * 1000));
          response = await send();
        }
        if (!response.ok) {
          throw new Error(`Device rejected ${method} ${path} (${response.status})`);
        }
        if (path.includes("SaveBr.json")) {
          this.state.configModified = false;
        } else if (path.endsWith(".ini") && requestOptions?.method === "POST") {
          this.state.configModified = true;
        }
        this.state.connected = true;
        return path.endsWith(".ini") ? response.text() : response.json();
      })
      .then((data) => {
        return new Promise((resolve) => setTimeout(() => resolve(data), 10)); // Delay to not overload the PICO
      })
      .catch((e) => {
        this.state.connected = false;
        throw new Error(e);
      });
  }
}

let store = Object.freeze(new GaTasStore());
export default store;
