from __future__ import annotations

import pytest

from pages.api_client import DeviceApi, DeviceApiError


def test_invalid_ini_returns_400_without_mutation(api: DeviceApi) -> None:
    before = api.get("/api/Config.ini")

    with pytest.raises(DeviceApiError) as error:
        api.request(
            "POST",
            "/api/Config/aircraft.BROKEN.ini",
            "[aircraft.BROKEN]\ncallSign=BROKEN\naddress",
            headers={"Content-Type": "text/plain"},
        )

    assert error.value.status == 400
    assert api.get("/api/Config.ini") == before

