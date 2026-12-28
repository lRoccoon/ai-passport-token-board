"""Public snapshot contract and bounded, canonical DASH3 encoding (stdlib only)."""
import json
from pathlib import Path

VERSION = "tokenboard.snapshot/v1"
MONEY = ("used", "total", "left", "top_used", "top_total", "top_left", "days", "daily", "mtok_x10")
ICONS = ["gemini", "claude", "openai", "volcengine", "generic"]


def obj(fields, optional=()):
    return dict(type="object", properties=fields, additionalProperties=False,
                required=[k for k in fields if k not in optional])


def integer(maximum=2147483647, minimum=0):
    return dict(type="integer", minimum=minimum, maximum=maximum)


def string(length, minimum=1):
    return dict(type="string", minLength=minimum, maxLength=length, pattern="^[ -~]*$",
                **{"not": {"pattern": "[^ -~]"}})


def array(items, minimum=0):
    return dict(type="array", items=items, minItems=minimum, maxItems=4)


timestamp = integer(4294967295, 1)
window = obj(dict(label=string(6), role=dict(enum=["short", "long", "extra"]),
                  pct_x10=integer(1000), reset=integer(4294967295), span_s=integer(4294967295),
                  sampled_at=integer(4294967295)))
money = obj({**dict.fromkeys(MONEY, integer()), "days": integer(65535),
             "mtok_x10": dict(integer(), type=["integer", "null"])})
card = obj(dict(id=string(32), sampled_at=integer(4294967295), ok=dict(type="boolean"),
                title=string(10), sub=string(20, 0), icon=dict(enum=ICONS), windows=array(window),
                money=money, route=obj(dict(label=string(10), cents=integer()))), ("money", "route"))
card["if"] = {"properties": {"ok": {"const": True}}}
card["then"] = {"anyOf": [
    {"properties": {"windows": {"minItems": 1}}},
    {"required": ["money"]},
    {"required": ["route"]},
]}
SCHEMA = obj(dict(schema=dict(enum=[VERSION]), t=timestamp, tz=integer(1439, -1439),
                  cards=array(card, 1)))
SCHEMA["$schema"] = "https://json-schema.org/draft/2020-12/schema"


SCHEMA["description"] = ("Use JSON integer literals for numeric fields. Sync rejects decimal "
                         "and exponent notation even when the value is integral.")


def check(value, spec=SCHEMA):
    """Check exactly the subset of JSON Schema used above, without coercion."""
    if "enum" in spec:
        valid = value in spec["enum"]
    elif spec["type"] == "object":
        fields = spec["properties"]
        valid = isinstance(value, dict) and set(spec["required"]) <= value.keys() <= fields.keys()
        if valid:
            for key, item in value.items():
                check(item, fields[key])
    elif spec["type"] == "array":
        valid = isinstance(value, list) and spec["minItems"] <= len(value) <= spec["maxItems"]
        if valid:
            for item in value:
                check(item, spec["items"])
    elif spec["type"] == "string":
        valid = (isinstance(value, str) and spec["minLength"] <= len(value) <= spec["maxLength"]
                 and all(32 <= ord(c) <= 126 for c in value))
    elif spec["type"] == "boolean":
        valid = type(value) is bool
    elif value is None:
        valid = "null" in spec["type"]
    else:
        valid = type(value) is int and spec["minimum"] <= value <= spec["maximum"]
    if not valid:
        raise ValueError("invalid snapshot")


def validate(data):
    check(data)
    for c in data["cards"]:
        if c["ok"] and not (c["windows"] or "money" in c or "route" in c):
            raise ValueError("empty card")


def merge(sources):
    # Keep the owning snapshot with each winner. Losing sources must not
    # advance the clock of the cards actually displayed on the board.
    cards, groups = {}, {}
    for data in sources:
        validate(data)
        for c in data["cards"]:
            key = c["id"]
            if key not in cards and len(cards) == 4:
                continue
            if key not in cards or c["sampled_at"] > cards[key][0]["sampled_at"]:
                cards[key] = c, data
            group = groups.setdefault(key, [])
            for w in c["windows"]:
                group.append((w, data, c["ok"]))
    result, successful = [], []
    for key, (c, owner) in cards.items():
        # Filter before ranking. A newer failed window must not evict a good one.
        slots = {}
        for w, data, card_ok in groups[key]:
            if c["ok"] and not card_ok:
                continue
            slot = w["role"] if w["role"] != "extra" else ("extra", w["label"])
            if slot not in slots or w["sampled_at"] > slots[slot][0]["sampled_at"]:
                slots[slot] = w, data, card_ok
        wins = sorted(slots.values(),
                      key=lambda item: (item[0]["role"] == "extra", -item[0]["sampled_at"]))[:4]
        result.append(dict(c, windows=[w for w, _, _ in wins]))
        if c["ok"]:
            successful.append(owner)
            successful.extend(source for _, source, card_ok in wins if card_ok)
    latest = max(successful or sources, key=lambda s: s["t"])
    return dict(latest, cards=result)


def encode(data):
    validate(data)
    cards = []
    for c in data["cards"]:
        wins = [[w[k] for k in ("label", "role", "pct_x10", "reset", "span_s")]
                for w in c["windows"]]
        m, r = c.get("money"), c.get("route")
        cards.append([c["ok"], c["icon"], c["title"], c["sub"], wins,
                      [m[k] for k in MONEY] if m else None, [r["label"], r["cents"]] if r else None])
    line = "DASH3 " + json.dumps(dict(t=data["t"], tz=data["tz"], cards=cards), separators=(",", ":"))
    if len(line) >= 1024:
        raise ValueError("frame too long")
    return line


if __name__ == "__main__":
    path = Path(__file__).resolve().parents[1] / "schema/snapshot.v1.json"
    path.write_text(json.dumps(SCHEMA, indent=2) + "\n")
