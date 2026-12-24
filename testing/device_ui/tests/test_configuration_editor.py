from __future__ import annotations

import re
import uuid

import pytest
from playwright.sync_api import Page, expect

from pages.api_client import DeviceApi


def pretty_config(text: str) -> str:
    lines = [line.strip() for line in text.splitlines() if line.strip()]
    formatted: list[str] = []
    for line in lines:
        if re.fullmatch(r"\[[^\]\r\n]+\]", line) and formatted:
            formatted.append("")
        formatted.append(line)
    return "\n".join(formatted)


def compact_config(text: str) -> str:
    return "\n".join(line.strip() for line in text.splitlines() if line.strip())


def split_config(text: str) -> tuple[str, str]:
    board_prefixes = ("PICO_2RADIO.", "WAVESHARE_LITE.", "GATAS_DUAL_LR2021.")
    sections: list[dict] = []
    pending: list[str] = []
    current: dict | None = None

    for line in compact_config(text).splitlines():
        header = re.fullmatch(r"\[([^\]\r\n]+)\]", line)
        if header:
            if current:
                sections.append(current)
            current = {"name": header.group(1), "lines": [*pending, line]}
            pending = []
        elif line.startswith(("#", ";")):
            pending.append(line)
        elif current:
            current["lines"].extend([*pending, line])
            pending = []
        else:
            pending.append(line)

    if current:
        current["lines"].extend(pending)
        sections.append(current)
    elif pending:
        sections.append({"name": "", "lines": pending})

    hardware: list[str] = []
    software: list[str] = []
    hardware_block = False
    for section in sections:
        if any(re.fullmatch(r"#\s*HARDWARE\s*", line, re.IGNORECASE) for line in section["lines"]):
            hardware_block = True
        if any(re.fullmatch(r"#\s*SOFTWARE\s*", line, re.IGNORECASE) for line in section["lines"]):
            hardware_block = False
        is_hardware = section["name"] == "hardware" or section["name"].startswith(board_prefixes) or hardware_block
        (hardware if is_hardware else software).extend(section["lines"])

    return "\n".join(software), "\n".join(hardware)


@pytest.mark.persistence
def test_editor_applies_and_flash_persists_configuration(page: Page, api: DeviceApi, device_url: str) -> None:
    original = api.get('/api/Config.ini')
    status = api.get_section('status')
    assert status['dirty'] is False, 'test requires a clean starting configuration'
    marker = f'# editor-test-{uuid.uuid4().hex}'
    hardware_marker = f'# hardware-editor-test-{uuid.uuid4().hex}'
    software_original, hardware_original = split_config(original)
    software_formatted = pretty_config(software_original)
    hardware_formatted = pretty_config(hardware_original)
    software_changed = software_formatted + '\n' + marker
    hardware_changed = hardware_formatted + '\n' + hardware_marker
    stored = compact_config(f'{software_changed}\n{hardware_changed}')

    try:
        page.goto(device_url, wait_until='domcontentloaded')
        page.get_by_role('link', name='Actions').click()
        expect(page.get_by_role('button', name='Download configuration')).to_be_visible()
        assert page.locator('input[type="file"]').count() == 0
        page.get_by_role('button', name='Edit configuration').click()
        editor = page.get_by_label('Software settings (INI)')
        expect(editor).to_have_value(software_formatted, timeout=15000)

        editor.fill('[invalid]\nvalue=1\n')
        page.get_by_role('button', name='Apply configuration').click()
        expect(page.get_by_role('status')).to_contain_text('rejected')
        assert api.get('/api/Config.ini') == original

        editor.fill(software_changed)
        page.get_by_role('button', name='Hardware').click()
        hardware_editor = page.get_by_label('Hardware configuration (INI)')
        expect(hardware_editor).to_have_value(hardware_formatted)
        hardware_editor.fill(hardware_changed)
        page.get_by_role('button', name='Software settings').click()
        expect(editor).to_have_value(software_changed)
        expect(page.get_by_role('button', name='Flash')).to_be_disabled()
        page.get_by_role('button', name='Apply configuration').click()
        expect(page.get_by_role('status')).to_contain_text('Configuration applied')
        assert api.get('/api/Config.ini') == stored
        flash = page.get_by_role('button', name='Flash')
        expect(flash).to_be_enabled()
        # Flash triggers a store reload; wait for its final INI read before
        # issuing a separate request from the test client.
        with page.expect_response('**/api/Config/status.ini', timeout=15000) as reload_status:
            flash.click()
        expect(flash).to_be_disabled(timeout=15000)
        response = reload_status.value
        assert response.status == 200
        assert response.finished() is None
        status = api.get_section('status')
        assert status['dirty'] is False
        assert status['pStoreSize'] > 0
        api.restart()
        api.wait_ready(timeout=60)
        assert api.get('/api/Config.ini') == stored
    finally:
        api.wait_ready(timeout=60)
        api.post('/api/Config.ini', original)
        api.save()
        assert api.get_section('status')['dirty'] is False
        api.restart()
        api.wait_ready(timeout=60)
        assert api.get('/api/Config.ini') == original
