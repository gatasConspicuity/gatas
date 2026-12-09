from __future__ import annotations

import pytest
from playwright.sync_api import Page

from pages.aircraft_page import AircraftPage
from pages.api_client import DeviceApi


@pytest.mark.aircraft_mutation
def test_add_and_remove_aircraft(
    page: Page,
    device_url: str,
    api: DeviceApi,
    temporary_callsign: str,
    original_general_config: dict,
) -> None:
    aircraft = {
        "callSign": temporary_callsign,
        "category": "Small",
        "addressType": "OGN",
        "address": 0x123456,
        "privacy": False,
        "noTrack": False,
        "groundStation": False,
        "heightAboveGps": 0,
        "protocols": [{"OGN": {"mode": "RX"}}],
    }
    ui = AircraftPage(page, device_url)

    try:
        ui.open()
        ui.add(aircraft)
        assert api.wait_for_aircraft(temporary_callsign, timeout=5) == aircraft

        ui.select(temporary_callsign)
        assert api.wait_for_active_aircraft(temporary_callsign)
        ui.delete_selected(temporary_callsign)
        assert api.get_aircraft(temporary_callsign) is None
    finally:
        api.set_section("config", original_general_config)
        if api.get_aircraft(temporary_callsign) is not None:
            api.delete_aircraft(temporary_callsign)
        if not original_general_config.get("_dirty", True):
            api.save()
