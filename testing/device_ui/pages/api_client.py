from __future__ import annotations

import json
import time
from typing import Any
from urllib.error import HTTPError, URLError
from urllib.request import Request, urlopen


LIST_FIELDS = {"modules", "defaultPorts", "capabilities"}
RECORD_FIELDS = {"clients", "ips", "protocols"}


def section_fields(text: str) -> dict | None:
    if not text:
        return None
    fields: dict[str, Any] = {}
    for raw in text.splitlines():
        line = raw.strip(" \t")
        if not line or line[0] in "[#;":
            continue
        key, value = (part.strip(" \t") for part in line.split("=", 1))
        parts = key.split(".")
        leaf = parts.pop()
        target = fields
        for part in parts:
            target = target.setdefault(part, {})
        if leaf in LIST_FIELDS or leaf in RECORD_FIELDS:
            if not (value.startswith("[") and value.endswith("]")) or any(c in value[1:-1] for c in "[]"):
                raise ValueError(f"Expected a bracketed list for {leaf}")
            if leaf in RECORD_FIELDS and value[1:-1].strip(" \t"):
                raise ValueError(f"Use indexed records for {leaf}")
            items = [item.strip(" \t") for item in value[1:-1].split(",") if item.strip(" \t")]
            target[leaf] = [int(item) for item in items] if leaf == "defaultPorts" else items
        elif len(value) >= 2 and value.startswith('"') and value.endswith('"'):
            target[leaf] = value[1:-1]
        elif leaf in ("aircraftId", "callSign", "category", "addressType", "type", "pilotname",
                      "ssid", "password", "ip", "localName", "pinCode", "ntpServer", "mode"):
            target[leaf] = value
        else:
            try:
                target[leaf] = json.loads(value)
            except ValueError:
                target[leaf] = value
    for name in RECORD_FIELDS:
        records = fields.get(name)
        if isinstance(records, dict):
            fields[name] = [records[index] for index in sorted(records, key=int)]
    return fields


def section_body(name: str, values: dict) -> str:
    lines = [f"[{name}]"]

    def append(key, value):
        if isinstance(value, dict):
            for field, entry in value.items():
                append(f"{key}.{field}", entry)
        elif isinstance(value, list) and key in RECORD_FIELDS and value:
            for index, entry in enumerate(value):
                append(f"{key}.{index}", entry)
        else:
            if isinstance(value, list):
                value = "[" + ",".join(map(str, value)) + "]"
            elif isinstance(value, bool):
                value = "true" if value else "false"
            elif not isinstance(value, str):
                value = str(value)
            if value != value.strip(" \t") or (value.startswith('"') and value.endswith('"')):
                value = '"' + value + '"'
            lines.append(f"{key}={value}")

    for key, value in values.items():
        if key != "_dirty":
            append(key, value)
    return "\n".join(lines) + "\n"


class DeviceApiError(RuntimeError):
    def __init__(self, status: int | None, body: str, path: str) -> None:
        super().__init__(f"device request failed: status={status} path={path} body={body!r}")
        self.status = status
        self.body = body
        self.path = path


class DeviceApi:
    def __init__(self, base_url: str, timeout: float = 5) -> None:
        self.base_url = base_url.rstrip("/")
        self.timeout = timeout

    def request(
        self,
        method: str,
        path: str,
        payload: Any | None = None,
        headers: dict[str, str] | None = None,
    ) -> Any:
        ini = path.endswith(".ini")
        request_headers = {"Accept": "text/plain" if ini else "application/json"}
        if headers:
            request_headers.update(headers)

        body = None
        if payload is not None:
            body = payload.encode() if ini else json.dumps(payload, separators=(",", ":")).encode()
            request_headers["Content-Type"] = "text/plain; charset=utf-8" if ini else "application/json"

        request = Request(
            f"{self.base_url}{path}",
            data=body,
            headers=request_headers,
            method=method,
        )
        try:
            with urlopen(request, timeout=self.timeout) as response:
                content = response.read().decode()
        except HTTPError as error:
            content = error.read().decode(errors="replace")
            raise DeviceApiError(error.code, content, path) from error
        except URLError as error:
            raise DeviceApiError(None, str(error.reason), path) from error

        return content if ini else json.loads(content) if content else None

    def get(self, path: str) -> Any:
        return self.request("GET", path)

    def post(self, path: str, payload: Any) -> Any:
        return self.request("POST", path, payload)

    def get_section(self, name: str) -> dict | None:
        return section_fields(self.get(f"/api/Config/{name}.ini"))

    def set_section(self, name: str, fields: dict) -> None:
        self.post(f"/api/Config/{name}.ini", section_body(name, fields))

    def get_aircraft(self, callsign: str) -> dict | None:
        return self.get_section(f"aircraft.{callsign}")

    def set_aircraft(self, callsign: str, fields: dict) -> None:
        self.set_section(f"aircraft.{callsign}", fields)

    def delete_aircraft(self, callsign: str) -> Any:
        return self.request(
            "POST",
            f"/api/Config/aircraft.{callsign}.ini",
            "delete",
            {"X-Method": "DELETE"},
        )

    def save(self) -> Any:
        return self.post("/api/Config/SaveBr.json", {})

    def persistent_matches_volatile(self) -> bool:
        try:
            self.post("/api/Config/CompareBr.json", {})
        except DeviceApiError as error:
            if error.status == 400:
                return False
            raise
        return True

    def restart(self) -> None:
        try:
            self.post("/api/Config/Restart.json", {})
        except (DeviceApiError, TimeoutError, ConnectionError):
            # The watchdog can reset the connection before lwIP sends the body.
            pass

    def wait_ready(self, timeout: float = 30) -> dict:
        deadline = time.monotonic() + timeout
        last_error: Exception | None = None
        while time.monotonic() < deadline:
            try:
                value = self.get_section("status")
                if isinstance(value, dict):
                    return value
            except DeviceApiError as error:
                last_error = error
            time.sleep(0.25)
        raise TimeoutError(f"device did not become ready: {last_error}")

    def wait_for_aircraft(self, callsign: str, timeout: float = 5) -> dict | None:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            value = self.get_aircraft(callsign)
            if isinstance(value, dict):
                return value
            time.sleep(0.1)
        return None

    def wait_for_active_aircraft(self, callsign: str, timeout: float = 5) -> bool:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            config = self.get_section("config")
            if config.get("aircraftId") == callsign:
                return True
            time.sleep(0.1)
        return False
