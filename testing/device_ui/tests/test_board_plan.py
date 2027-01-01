import json
from pathlib import Path

import pytest

from board_plan import AdsbReceiveTest, load_plan


PLAN = Path(__file__).parents[1] / "board_plans" / "gatas_two_boards.json"


def test_two_board_plan_lists_both_sx1262_radios_and_lr2021_adsb_receiver() -> None:
    tests = load_plan(PLAN)
    assert len(tests) == 2
    check = tests[0]
    assert tuple(board.name for board in check.boards) == ("gatas_custom", "gatas_dual_lr2021")
    assert check.protocols == ("FLARM", "ADSL", "OGN", "FANET")
    assert check.directions == ("1-TO-2", "2-TO-1")
    assert check.boards[0].radios == ("Sx1262_0", "Sx1262_1")
    assert check.boards[1].radios == ("Lr2021_0", "Lr2021_1")
    adsb = tests[1]
    assert isinstance(adsb, AdsbReceiveTest)
    assert adsb.board.name == "gatas_dual_lr2021"
    assert adsb.radio == "Lr2021_1"


@pytest.mark.parametrize("problem", ["unknown_test", "unknown_board", "unknown_protocol", "duplicate_board",
                                     "adsb_unselected_radio"])
def test_plan_rejects_invalid_checks_before_contacting_boards(tmp_path: Path, problem: str) -> None:
    data = json.loads(PLAN.read_text())
    if problem == "unknown_test":
        data["tests"][0]["type"] = "unknown"
    elif problem == "unknown_board":
        data["tests"][0]["boards"][1] = "unknown"
    elif problem == "unknown_protocol":
        data["tests"][0]["protocols"] = ["unknown"]
    elif problem == "duplicate_board":
        data["boards"][1]["id"] = data["boards"][0]["id"]
    else:
        data["tests"][1]["radio"] = "Sx1262_0"
    path = tmp_path / "plan.json"
    path.write_text(json.dumps(data))
    with pytest.raises(ValueError):
        load_plan(path)
