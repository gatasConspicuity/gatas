const textFields = new Set([
  "aircraftId", "callSign", "category", "addressType", "type", "pilotname",
  "ssid", "password", "ip", "localName", "pinCode", "ntpServer", "mode",
]);
const listFields = new Set(["modules", "capabilities", "defaultPorts"]);
const arrayFields = new Set(["clients", "ips", "protocols"]);
const reservedFields = new Set(["__proto__", "constructor", "prototype"]);
const trim = value => value.replace(/^[ \t]+|[ \t]+$/g, "");

function listItems(raw) {
  if (!/^\[[^\[\]]*\]$/.test(raw)) throw new Error("Expected a bracketed INI list");
  return raw.slice(1, -1).split(",").map(trim).filter(Boolean);
}

export function compactConfig(text) {
  return text.split(/\r?\n/).map(line => line.trim()).filter(Boolean).join("\n");
}

export function formatConfig(text) {
  const formatted = [];
  for (const line of compactConfig(text).split("\n")) {
    if (/^\[[^\]\r\n]+\]$/.test(line) && formatted.length) formatted.push("");
    formatted.push(line);
  }
  return formatted.join("\n");
}

function configSections(text) {
  const sections = [];
  let pending = [];
  let current;

  for (const line of compactConfig(text).split("\n").filter(Boolean)) {
    const header = /^\[([^\]\r\n]+)\]$/.exec(line);
    if (header) {
      if (current) sections.push(current);
      current = { name: header[1], lines: [...pending, line] };
      pending = [];
    } else if (line.startsWith("#") || line.startsWith(";")) {
      pending.push(line);
    } else if (current) {
      current.lines.push(...pending, line);
      pending = [];
    } else {
      pending.push(line);
    }
  }

  if (current) {
    current.lines.push(...pending);
    sections.push(current);
  } else if (pending.length) {
    sections.push({ name: "", lines: pending });
  }
  return sections;
}

export function splitConfig(text, hardwareTypes = []) {
  const hardware = [];
  const software = [];
  let hardwareBlock = false;
  const boardPrefixes = hardwareTypes.filter(type => type && type !== "-").map(type => `${type}.`);

  for (const section of configSections(text)) {
    if (section.lines.some(line => /^#\s*HARDWARE\s*$/i.test(line))) hardwareBlock = true;
    if (section.lines.some(line => /^#\s*SOFTWARE\s*$/i.test(line))) hardwareBlock = false;
    const isHardware = section.name === "hardware" || boardPrefixes.some(prefix => section.name.startsWith(prefix)) || hardwareBlock;
    (isHardware ? hardware : software).push(...section.lines);
  }

  return {
    hardware: formatConfig(hardware.join("\n")),
    software: formatConfig(software.join("\n")),
  };
}

function scalar(key, raw) {
  if (raw.startsWith('"') && raw.endsWith('"') && raw.length >= 2) {
    return raw.slice(1, -1);
  }
  if (textFields.has(key)) return raw;
  if (raw === "true") return true;
  if (raw === "false") return false;
  if (/^[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?$/.test(raw)) {
    const number = Number(raw);
    if (Number.isFinite(number)) return number;
  }
  return raw;
}

export function parseConfig(text) {
  const sections = Object.create(null);
  let fields;
  for (const rawLine of text.split(/\r?\n/)) {
    const line = trim(rawLine);
    if (!line || line.startsWith("#") || line.startsWith(";")) continue;
    if (line.startsWith("[") && line.endsWith("]")) {
      fields = {};
      sections[line.slice(1, -1)] = fields;
      continue;
    }
    const equals = line.indexOf("=");
    if (!fields || equals < 0) continue;
    const [key, ...children] = trim(line.slice(0, equals)).split(".");
    if ([key, ...children].some(part => reservedFields.has(part))) continue;
    const raw = trim(line.slice(equals + 1));
    if (!children.length && (listFields.has(key) || arrayFields.has(key))) {
      const items = listItems(raw);
      if (arrayFields.has(key) && items.length) throw new Error(`Use indexed records for ${key}`);
      fields[key] = key === "defaultPorts" ? items.map(value => scalar("", value)) : items;
      continue;
    }
    const parts = [key, ...children];
    const leaf = parts.pop();
    let target = fields;
    for (const [index, part] of parts.entries()) {
      if (!Object.prototype.hasOwnProperty.call(target, part)) {
        const next = index + 1 === parts.length ? leaf : parts[index + 1];
        const child = index === 0 && arrayFields.has(part) && /^\d{1,2}$/.test(next) ? [] : {};
        Object.defineProperty(target, part, { value: child, writable: true, enumerable: true, configurable: true });
      }
      target = target[part];
      if (!target || typeof target !== "object") break;
    }
    if (target && typeof target === "object" && (!Array.isArray(target) || /^\d{1,2}$/.test(leaf))) {
      Object.defineProperty(target, leaf, { value: scalar(leaf, raw), writable: true, enumerable: true, configurable: true });
    }
  }
  return sections;
}

export function encodeSection(name, fields) {
  const lines = [`[${name}]`];

  function write(key, value) {
    if (listFields.has(key)) {
      if (!Array.isArray(value) || value.some(item => /[\[\],\r\n\x00]/.test(String(item)))) {
        throw new Error(`Invalid INI list for ${key}`);
      }
      lines.push(`${key}=[${value.join(",")}]`);
    } else if (Array.isArray(value) && value.length === 0) {
      lines.push(`${key}=[]`);
    } else if (value !== null && typeof value === "object") {
      for (const [child, entry] of Object.entries(value)) {
        write(`${key}.${child}`, entry);
      }
    } else if (value != null) {
      const raw = String(value);
      if (/[\r\n\x00]/.test(raw)) throw new Error(`Invalid line break in ${key}`);
      const quoted = raw !== trim(raw) || (raw.startsWith('"') && raw.endsWith('"'));
      lines.push(`${key}=${quoted ? `"${raw}"` : raw}`);
    }
  }

  for (const [key, value] of Object.entries(fields)) write(key, value);
  return lines.join("\n") + "\n";
}

export function protocolMode(protocol, value) {
  const mode = typeof value === "string" ? value.toUpperCase() : "OFF";
  if (protocol === "ADSB") {
    return mode === "RX" || mode === "RX_TX" ? "RX" : "OFF";
  }
  return ["RX", "TX", "RX_TX"].includes(mode) ? mode : "OFF";
}
