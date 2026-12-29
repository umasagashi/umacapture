"""The recognizer's part of a record.json the app stored, for comparison with a golden.

The goldens hold the recognizer's own output, `recognized.json`. The app, on Windows and on the web,
composes that file into `record.json` and adds fields of its own, so a record read from the app's
store is compared through `recognized_part`. Both live checks use it: `tool/live_capture_test/`
(the Windows app) and `tool/web_e2e/` (the web app in Chrome).
"""

from __future__ import annotations

# The `metadata` fields of a stored record.json that the app writes beside the recognizer's result
# and no golden states. This is the one list of them; any other field a golden does not have stays in
# the comparison and is a mismatch, so a field added to the app's `Metadata`
# (lib/src/chara_detail/chara_detail_record.dart) fails the scenarios until it is judged here.
#
# Two more things the app places are deliberately NOT here, because they are judged:
# `relation_bonus` (the multi-clip goldens state it) and the parent slots of `record_id`
# (`normalize` drops the key, and `expect_links` reads it off the raw file).
APP_METADATA_KEYS = (
    # When the body was written. Set by `composeBodyWrite` as recognized.json is composed.
    "body_written_at",
    # The hashes of the images the body was read from, where the game screen falls on them, and the
    # hash of trainee.jpg. A capture writes none; `placeOnRecord` places the three together the first
    # time they are needed, which in a scenario is the merge (`_bound` in enhancement_merge.dart).
    "binding",
    "geometry",
    "icon",
)


def recognized_part(golden_suite, record: dict) -> dict:
    """`record` in the goldens' form: the golden suite's `normalize`, less APP_METADATA_KEYS.

    `golden_suite` is the module `native/test/integration/run.py`. Raises on a record whose `metadata`
    is missing or not an object.
    """
    result = golden_suite.normalize(record)
    for key in APP_METADATA_KEYS:
        result["metadata"].pop(key, None)
    return result
