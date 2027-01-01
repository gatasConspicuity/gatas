from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor
from threading import Barrier
from urllib.error import HTTPError
from urllib.request import Request, urlopen

import pytest


def get_config(device_url: str, path: str, barrier: Barrier | None = None) -> bytes:
    if barrier is not None:
        barrier.wait(timeout=10)
    request = Request(f"{device_url}{path}", headers={"Accept": "text/plain"})
    try:
        with urlopen(request, timeout=10) as response:
            if response.status != 200:
                pytest.fail(f"{path} returned HTTP {response.status}")
            return response.read()
    except HTTPError as error:
        pytest.fail(f"{path} returned HTTP {error.code}")


def test_concurrent_config_reads_complete_without_corrupting_responses(device_url: str) -> None:
    full_config = "/api/Config.ini"
    paths = (full_config, "/api/Config/hardware.ini", "/api/Config/Modules.ini")
    expected = {path: get_config(device_url, path) for path in paths}

    with ThreadPoolExecutor(max_workers=len(paths)) as executor:
        for burst in range(32):
            barrier = Barrier(len(paths))
            futures = [executor.submit(get_config, device_url, path, barrier) for path in paths]
            for path, future in zip(paths, futures):
                if future.result(timeout=15) != expected[path]:
                    pytest.fail(f"{path} returned different configuration bytes during burst {burst + 1}")

    if get_config(device_url, full_config) != expected[full_config]:
        pytest.fail("Full configuration changed after the concurrent reads")
