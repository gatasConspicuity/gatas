from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor
from threading import Barrier
from urllib.error import HTTPError
from urllib.request import Request, urlopen

import pytest


def get_config_at_barrier(device_url: str, barrier: Barrier) -> tuple[int, dict[str, str], bytes]:
    barrier.wait(timeout=10)
    request = Request(f"{device_url}/api/Config.ini", headers={"Accept": "text/plain"})
    try:
        with urlopen(request, timeout=10) as response:
            return response.status, dict(response.headers.items()), response.read()
    except HTTPError as error:
        return error.code, dict(error.headers.items()), error.read()


def test_concurrent_config_reads_are_slowed_without_corrupting_response(device_url: str) -> None:
    """The device must reject overlapping INI reads with 429 and recover afterward."""
    requests_per_burst = 4
    successful_bodies: list[bytes] = []
    slowdown_responses: list[tuple[dict[str, str], bytes]] = []

    with ThreadPoolExecutor(max_workers=requests_per_burst) as executor:
        for _ in range(32):
            barrier = Barrier(requests_per_burst)
            futures = [executor.submit(get_config_at_barrier, device_url, barrier) for _ in range(requests_per_burst)]
            responses = [future.result(timeout=15) for future in futures]

            for status, headers, body in responses:
                if status == 200:
                    successful_bodies.append(body)
                elif status == 429:
                    slowdown_responses.append((headers, body))
                else:
                    pytest.fail(f"unexpected config-read status {status}: {body[:200]!r}")

    assert successful_bodies, "no full configuration response completed"
    assert all(body == successful_bodies[0] for body in successful_bodies), "concurrent reads corrupted the INI body"
    assert slowdown_responses, "device never returned 429 during concurrent configuration reads"
    for headers, body in slowdown_responses:
        assert headers.get("Retry-After") == "1"
        assert body == b"Configuration is busy; retry shortly.\n"

    with urlopen(f"{device_url}/api/Config.ini", timeout=10) as response:
        assert response.status == 200
        assert response.read() == successful_bodies[0]
