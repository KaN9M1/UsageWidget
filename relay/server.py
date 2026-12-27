#!/usr/bin/env python3
"""
UsageWidget Relay Server (zero-dependency Python 3 standard library).

Endpoints:
  PUT  /api/v1/usage/{source}   Write/update quota snapshot (Bearer WRITE_KEY)
  GET  /api/v1/usage/{source}   Read latest quota snapshot  (Bearer READ_KEY)
  GET  /api/v1/summary          Read all sources + staleness (Bearer READ_KEY)
  GET  /healthz                 Health check (no auth, no data leaked)
"""

from __future__ import annotations

import hmac
import json
import logging
from logging.handlers import RotatingFileHandler
import math
import os
from pathlib import Path
import re
import signal
import sys
import tempfile
import threading
import time
from datetime import datetime, timedelta, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Any
from urllib.parse import urlparse

SOURCE_RE = re.compile(r"^[a-z0-9][a-z0-9-]{0,31}$")
ISO_LIKE_RE = re.compile(r"^\d{4}-\d{2}-\d{2}[T ]\d{2}:\d{2}(:\d{2}(\.\d+)?)?(Z|[+-]\d{2}:?\d{2}|\s+[A-Z]{2,5})?$")
HUMAN_DATE_RE = re.compile(
    r"^(?P<mon>[A-Za-z]{3,9})\s+(?P<day>\d{1,2})(?:,?\s+(?P<year>\d{4}))?"
    r"(?:,?\s+at\s+|\s+|,\s*)(?P<hour>\d{1,2}):(?P<min>\d{2})(?::(?P<sec>\d{2}))?"
    r"(?:\s*(?P<ampm>AM|PM))?(?:\s+(?P<tz>[A-Z]{2,5}|[+-]\d{2}:?\d{2}))?$",
    re.IGNORECASE,
)
MONTH_MAP = {
    "jan": 1, "january": 1, "feb": 2, "february": 2, "mar": 3, "march": 3,
    "apr": 4, "april": 4, "may": 5, "jun": 6, "june": 6,
    "jul": 7, "july": 7, "aug": 8, "august": 8, "sep": 9, "sept": 9, "september": 9,
    "oct": 10, "october": 10, "nov": 11, "november": 11, "dec": 12, "december": 12,
}
TZ_ABBR_HOURS: dict[str, float] = {
    "UTC": 0, "GMT": 0, "Z": 0,
    "HKT": 8, "CST": 8, "SGT": 8, "BJT": 8, "AWST": 8,
    "JST": 9, "KST": 9,
    "IST": 5.5,
    "CET": 1, "CEST": 2, "BST": 1,
    "PST": -8, "PDT": -7, "MST": -7, "MDT": -6, "EST": -5, "EDT": -4,
}

SENSITIVE_VALUE_PATTERNS = [
    re.compile(r"\b(?:sk-[A-Za-z0-9_-]{12,}|sk_[A-Za-z0-9_-]{12,}|pk_[A-Za-z0-9_-]{12,})"),
    re.compile(r"\b(?:ghp|gho|ghu|ghs|ghr)_[A-Za-z0-9]{16,}"),
    re.compile(r"\bxox[baprs]-[A-Za-z0-9-]{12,}"),
    re.compile(r"\bAIza[0-9A-Za-z_-]{20,}"),
    re.compile(r"\bAKIA[0-9A-Z]{16}\b"),
    re.compile(r"\beyJ[A-Za-z0-9_-]{10,}\.[A-Za-z0-9_-]{10,}"),
    re.compile(r"(?i)\bbearer\s+\S{8,}"),
    re.compile(r"(?i)(?:cookie|sessionid|password|passwd|secret|apikey|api_key|access_token|refresh_token)\s*[:=]"),
    re.compile(r"[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}"),
]

UNIFIED_TOP_KEYS = {"schemaVersion", "source", "plan", "updatedAt", "status", "items"}
UNIFIED_ITEM_KEYS = {
    "id",
    "label",
    "labelEn",
    "kind",
    "remainingPercent",
    "usedPercent",
    "resetAt",
    "remainingTokens",
    "totalTokens",
    "currency",
    "balance",
    "grantedBalance",
    "toppedUpBalance",
    "available",
    "subText",
    "subTextEn",
}
ITEM_KINDS = {"quota", "balance", "tokens"}

LEGACY_MUSE_TOP_KEYS = {
    "plan",
    "usedPercent",
    "remainingPercent",
    "weeklyReset",
    "weekly",
    "permanent",
    "updatedAt",
}
LEGACY_MUSE_WEEKLY_KEYS = {"usedPercent", "remainingPercent", "reset"}
LEGACY_MUSE_PERM_KEYS = {"usedPercent", "remainingPercent", "remainingTokens", "totalTokens", "limitTokens"}


class ValidationError(ValueError):
    def __init__(self, code: str, message: str):
        super().__init__(message)
        self.code = code
        self.message = message


def load_env_file(path_str: str) -> None:
    if not path_str:
        return
    p = Path(path_str)
    if not p.is_file():
        return
    for raw in p.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        k, v = line.split("=", 1)
        k = k.strip()
        v = v.strip()
        if len(v) >= 2 and v[0] == v[-1] and v[0] in ("'", '"'):
            v = v[1:-1]
        if k and k not in os.environ:
            os.environ[k] = v


def utc_now_iso(ts: float | None = None) -> str:
    dt = datetime.fromtimestamp(time.time() if ts is None else ts, tz=timezone.utc)
    return dt.strftime("%Y-%m-%dT%H:%M:%SZ")


def is_finite_number(val: Any) -> bool:
    return isinstance(val, (int, float)) and not isinstance(val, bool) and math.isfinite(val)


def check_safe_string(val: Any, field: str, max_len: int) -> str:
    if not isinstance(val, str):
        raise ValidationError("invalid_type", f"Field '{field}' must be a string")
    s = val.strip()
    if len(s) > max_len:
        raise ValidationError("field_too_long", f"Field '{field}' exceeds max length {max_len}")
    for pat in SENSITIVE_VALUE_PATTERNS:
        if pat.search(s):
            raise ValidationError("sensitive_content_rejected", f"Field '{field}' contains disallowed sensitive pattern")
    return s


def check_percent(val: Any, field: str) -> float:
    if not is_finite_number(val):
        raise ValidationError("invalid_type", f"Field '{field}' must be a finite number")
    f = float(val)
    if f < 0.0 or f > 100.0:
        raise ValidationError("out_of_range", f"Field '{field}' must be within [0, 100]")
    return round(f, 2)


def check_non_neg_number(val: Any, field: str) -> float:
    if not is_finite_number(val):
        raise ValidationError("invalid_type", f"Field '{field}' must be a finite number")
    f = float(val)
    if f < 0.0:
        raise ValidationError("out_of_range", f"Field '{field}' must be >= 0")
    return f


def _parse_tz_offset(tz_str: str | None, default_hours: float = 8.0) -> timezone:
    if not tz_str:
        return timezone(timedelta(hours=default_hours))
    t = tz_str.strip().upper()
    if t in TZ_ABBR_HOURS:
        return timezone(timedelta(hours=TZ_ABBR_HOURS[t]))
    m = re.match(r"^([+-])(\d{2}):?(\d{2})$", t)
    if m:
        sign = 1 if m.group(1) == "+" else -1
        return timezone(sign * timedelta(hours=int(m.group(2)), minutes=int(m.group(3))))
    return timezone(timedelta(hours=default_hours))


def _parse_human_date(s: str, now_unix: float | None = None) -> str | None:
    m = HUMAN_DATE_RE.match(s.strip())
    if not m:
        return None
    mon = MONTH_MAP.get(m.group("mon").lower())
    if not mon:
        return None
    day = int(m.group("day"))
    hour = int(m.group("hour"))
    minute = int(m.group("min"))
    sec = int(m.group("sec") or "0")
    ampm = (m.group("ampm") or "").upper()
    if ampm:
        if not (1 <= hour <= 12):
            return None
        if ampm == "AM":
            hour = 0 if hour == 12 else hour
        else:
            hour = 12 if hour == 12 else hour + 12
    elif not (0 <= hour <= 23):
        return None
    if not (0 <= minute <= 59 and 0 <= sec <= 59):
        return None

    tz = _parse_tz_offset(m.group("tz"))
    now_dt = datetime.fromtimestamp(time.time() if now_unix is None else now_unix, tz=tz)
    year = int(m.group("year")) if m.group("year") else now_dt.year
    try:
        dt = datetime(year, mon, day, hour, minute, sec, tzinfo=tz)
    except ValueError:
        return None
    if not m.group("year") and (now_dt - dt).total_seconds() > 60 * 86400:
        try:
            dt = datetime(year + 1, mon, day, hour, minute, sec, tzinfo=tz)
        except ValueError:
            pass
    return dt.isoformat(timespec="seconds")


def normalize_timestamp(val: Any, field: str) -> str | None:
    if val is None:
        return None
    if isinstance(val, str):
        s = check_safe_string(val, field, 64)
        if not s:
            return None
        if ISO_LIKE_RE.match(s):
            # Convert trailing timezone abbr like "2026-12-30 01:41 HKT" to ISO-8601
            m_abbr = re.match(r"^(\d{4}-\d{2}-\d{2})[T ](\d{2}:\d{2})(?::(\d{2}))?\s+([A-Z]{2,5})$", s)
            if m_abbr:
                tz = _parse_tz_offset(m_abbr.group(4))
                hh, mm = map(int, m_abbr.group(2).split(":"))
                ss = int(m_abbr.group(3) or "0")
                yy, mo, dd = map(int, m_abbr.group(1).split("-"))
                try:
                    return datetime(yy, mo, dd, hh, mm, ss, tzinfo=tz).isoformat(timespec="seconds")
                except ValueError:
                    raise ValidationError("invalid_timestamp", f"Field '{field}' has invalid date/time")
            return s
        human = _parse_human_date(s)
        if human is not None:
            return human
        raise ValidationError("invalid_timestamp", f"Field '{field}' must be ISO-8601 or readable date/time")
    if is_finite_number(val):
        f = float(val)
        if f > 1e12:
            f /= 1000.0
        if f <= 0 or f > 4102444800:  # year 2100
            raise ValidationError("invalid_timestamp", f"Field '{field}' epoch out of range")
        return utc_now_iso(f)
    raise ValidationError("invalid_type", f"Field '{field}' must be ISO-8601 string or epoch number")


def normalize_percent_pair(obj: dict[str, Any], prefix: str) -> tuple[float | None, float | None]:
    rem = check_percent(obj["remainingPercent"], f"{prefix}.remainingPercent") if "remainingPercent" in obj and obj["remainingPercent"] is not None else None
    used = check_percent(obj["usedPercent"], f"{prefix}.usedPercent") if "usedPercent" in obj and obj["usedPercent"] is not None else None
    if rem is None and used is not None:
        rem = round(max(0.0, min(100.0, 100.0 - used)), 2)
    elif used is None and rem is not None:
        used = round(max(0.0, min(100.0, 100.0 - rem)), 2)
    return rem, used


def validate_and_normalize_legacy_muse(source: str, payload: dict[str, Any]) -> dict[str, Any]:
    extra_keys = set(payload.keys()) - LEGACY_MUSE_TOP_KEYS
    if extra_keys:
        raise ValidationError("unknown_field", f"Disallowed top-level fields: {', '.join(sorted(extra_keys))}")

    out: dict[str, Any] = {"schemaVersion": 1, "source": source}
    if "plan" in payload and payload["plan"] is not None:
        plan = check_safe_string(payload["plan"], "plan", 64)
        if plan:
            out["plan"] = plan
    if "updatedAt" in payload and payload["updatedAt"] is not None:
        ts = normalize_timestamp(payload["updatedAt"], "updatedAt")
        if ts:
            out["updatedAt"] = ts

    # Validate top-level summary fields if present
    if "usedPercent" in payload and payload["usedPercent"] is not None:
        check_percent(payload["usedPercent"], "usedPercent")
    if "remainingPercent" in payload and payload["remainingPercent"] is not None:
        check_percent(payload["remainingPercent"], "remainingPercent")
    top_reset = None
    if "weeklyReset" in payload and payload["weeklyReset"] is not None:
        top_reset = normalize_timestamp(payload["weeklyReset"], "weeklyReset")

    items: list[dict[str, Any]] = []

    if "weekly" in payload and payload["weekly"] is not None:
        w = payload["weekly"]
        if not isinstance(w, dict):
            raise ValidationError("invalid_type", "Field 'weekly' must be an object")
        bad = set(w.keys()) - LEGACY_MUSE_WEEKLY_KEYS
        if bad:
            raise ValidationError("unknown_field", f"Disallowed fields in 'weekly': {', '.join(sorted(bad))}")
        rem, used = normalize_percent_pair(w, "weekly")
        if rem is None:
            raise ValidationError("missing_field", "Field 'weekly' requires remainingPercent or usedPercent")
        w_item: dict[str, Any] = {
            "id": "weekly",
            "label": "每周",
            "labelEn": "Weekly",
            "kind": "quota",
            "remainingPercent": rem,
            "usedPercent": used,
        }
        rst = normalize_timestamp(w["reset"], "weekly.reset") if "reset" in w and w["reset"] is not None else top_reset
        if rst:
            w_item["resetAt"] = rst
        items.append(w_item)

    if "permanent" in payload and payload["permanent"] is not None:
        p = payload["permanent"]
        if not isinstance(p, dict):
            raise ValidationError("invalid_type", "Field 'permanent' must be an object")
        bad = set(p.keys()) - LEGACY_MUSE_PERM_KEYS
        if bad:
            raise ValidationError("unknown_field", f"Disallowed fields in 'permanent': {', '.join(sorted(bad))}")
        rem, used = normalize_percent_pair(p, "permanent")
        if rem is None:
            raise ValidationError("missing_field", "Field 'permanent' requires remainingPercent or usedPercent")
        p_item: dict[str, Any] = {
            "id": "permanent",
            "label": "永久",
            "labelEn": "Permanent",
            "kind": "tokens",
            "remainingPercent": rem,
            "usedPercent": used,
        }
        if "remainingTokens" in p and p["remainingTokens"] is not None:
            p_item["remainingTokens"] = int(round(check_non_neg_number(p["remainingTokens"], "permanent.remainingTokens")))
        tot_key = "totalTokens" if "totalTokens" in p else ("limitTokens" if "limitTokens" in p else None)
        if tot_key and p[tot_key] is not None:
            p_item["totalTokens"] = int(round(check_non_neg_number(p[tot_key], f"permanent.{tot_key}")))
        items.append(p_item)

    if not items:
        raise ValidationError("missing_field", "Muse payload must include 'weekly' or 'permanent'")

    out["items"] = items
    return out


def validate_and_normalize_unified(source: str, payload: dict[str, Any]) -> dict[str, Any]:
    extra_keys = set(payload.keys()) - UNIFIED_TOP_KEYS
    if extra_keys:
        raise ValidationError("unknown_field", f"Disallowed top-level fields: {', '.join(sorted(extra_keys))}")

    if "schemaVersion" in payload and payload["schemaVersion"] != 1:
        raise ValidationError("unsupported_schema", "schemaVersion must be 1")

    if "source" in payload and payload["source"] is not None:
        declared = check_safe_string(payload["source"], "source", 32).lower()
        if declared and declared != source:
            raise ValidationError("source_mismatch", f"Payload source '{declared}' does not match path '{source}'")

    raw_items = payload.get("items")
    if not isinstance(raw_items, list) or not raw_items or len(raw_items) > 32:
        raise ValidationError("invalid_items", "Field 'items' must be a non-empty array (1..32 items)")

    out: dict[str, Any] = {"schemaVersion": 1, "source": source}
    if "plan" in payload and payload["plan"] is not None:
        plan = check_safe_string(payload["plan"], "plan", 64)
        if plan:
            out["plan"] = plan
    if "status" in payload and payload["status"] is not None:
        status = check_safe_string(payload["status"], "status", 120)
        if status:
            out["status"] = status
    if "updatedAt" in payload and payload["updatedAt"] is not None:
        ts = normalize_timestamp(payload["updatedAt"], "updatedAt")
        if ts:
            out["updatedAt"] = ts

    norm_items: list[dict[str, Any]] = []
    for idx, raw_item in enumerate(raw_items):
        if not isinstance(raw_item, dict):
            raise ValidationError("invalid_type", f"items[{idx}] must be an object")
        bad = set(raw_item.keys()) - UNIFIED_ITEM_KEYS
        if bad:
            raise ValidationError("unknown_field", f"Disallowed fields in items[{idx}]: {', '.join(sorted(bad))}")

        label = check_safe_string(raw_item.get("label", ""), f"items[{idx}].label", 64)
        if not label:
            raise ValidationError("missing_field", f"items[{idx}].label is required")

        kind = "quota"
        if "kind" in raw_item and raw_item["kind"] is not None:
            kind = check_safe_string(raw_item["kind"], f"items[{idx}].kind", 16)
            if kind not in ITEM_KINDS:
                raise ValidationError("invalid_value", f"items[{idx}].kind must be one of {sorted(ITEM_KINDS)}")

        item: dict[str, Any] = {"label": label, "kind": kind}
        if "id" in raw_item and raw_item["id"] is not None:
            item_id = check_safe_string(raw_item["id"], f"items[{idx}].id", 64)
            if item_id:
                item["id"] = item_id
        if "labelEn" in raw_item and raw_item["labelEn"] is not None:
            le = check_safe_string(raw_item["labelEn"], f"items[{idx}].labelEn", 64)
            if le:
                item["labelEn"] = le

        rem, used = normalize_percent_pair(raw_item, f"items[{idx}]")
        if rem is not None:
            item["remainingPercent"] = rem
            item["usedPercent"] = used

        if "resetAt" in raw_item and raw_item["resetAt"] is not None:
            rst = normalize_timestamp(raw_item["resetAt"], f"items[{idx}].resetAt")
            if rst:
                item["resetAt"] = rst

        if "remainingTokens" in raw_item and raw_item["remainingTokens"] is not None:
            item["remainingTokens"] = int(round(check_non_neg_number(raw_item["remainingTokens"], f"items[{idx}].remainingTokens")))
        if "totalTokens" in raw_item and raw_item["totalTokens"] is not None:
            item["totalTokens"] = int(round(check_non_neg_number(raw_item["totalTokens"], f"items[{idx}].totalTokens")))

        if "currency" in raw_item and raw_item["currency"] is not None:
            cur = check_safe_string(raw_item["currency"], f"items[{idx}].currency", 12)
            if cur:
                item["currency"] = cur
        if "balance" in raw_item and raw_item["balance"] is not None:
            if not is_finite_number(raw_item["balance"]):
                raise ValidationError("invalid_type", f"items[{idx}].balance must be a finite number")
            item["balance"] = round(float(raw_item["balance"]), 4)
        if "grantedBalance" in raw_item and raw_item["grantedBalance"] is not None:
            item["grantedBalance"] = round(check_non_neg_number(raw_item["grantedBalance"], f"items[{idx}].grantedBalance"), 4)
        if "toppedUpBalance" in raw_item and raw_item["toppedUpBalance"] is not None:
            item["toppedUpBalance"] = round(check_non_neg_number(raw_item["toppedUpBalance"], f"items[{idx}].toppedUpBalance"), 4)
        if "available" in raw_item and raw_item["available"] is not None:
            if not isinstance(raw_item["available"], bool):
                raise ValidationError("invalid_type", f"items[{idx}].available must be boolean")
            item["available"] = raw_item["available"]

        if "subText" in raw_item and raw_item["subText"] is not None:
            st = check_safe_string(raw_item["subText"], f"items[{idx}].subText", 96)
            if st:
                item["subText"] = st
        if "subTextEn" in raw_item and raw_item["subTextEn"] is not None:
            ste = check_safe_string(raw_item["subTextEn"], f"items[{idx}].subTextEn", 96)
            if ste:
                item["subTextEn"] = ste

        if "remainingPercent" not in item and "balance" not in item:
            raise ValidationError("missing_field", f"items[{idx}] requires remainingPercent/usedPercent or balance")

        norm_items.append(item)

    out["items"] = norm_items
    return out


def validate_payload(source: str, payload: Any) -> dict[str, Any]:
    if not isinstance(payload, dict):
        raise ValidationError("invalid_json", "Payload must be a JSON object")
    if "items" in payload:
        return validate_and_normalize_unified(source, payload)
    if "weekly" in payload or "permanent" in payload:
        return validate_and_normalize_legacy_muse(source, payload)
    raise ValidationError("invalid_schema", "Payload must provide 'items' (unified v1) or Muse 'weekly'/'permanent'")


class SlidingWindowRateLimiter:
    def __init__(self, read_rpm: int, write_rpm: int):
        self.read_rpm = max(1, read_rpm)
        self.write_rpm = max(1, write_rpm)
        self._lock = threading.Lock()
        self._buckets: dict[tuple[str, str], list[float]] = {}

    def allow(self, ip: str, bucket: str) -> tuple[bool, int]:
        limit = self.write_rpm if bucket == "write" else self.read_rpm
        now = time.monotonic()
        cutoff = now - 60.0
        key = (ip, bucket)
        with self._lock:
            hits = self._buckets.get(key)
            if hits is None:
                hits = []
                self._buckets[key] = hits
            # Drop expired timestamps
            idx = 0
            while idx < len(hits) and hits[idx] <= cutoff:
                idx += 1
            if idx:
                del hits[:idx]
            if len(hits) >= limit:
                retry_after = max(1, int(math.ceil(hits[0] + 60.0 - now)))
                return False, retry_after
            hits.append(now)
            # Periodic cleanup if table grows
            if len(self._buckets) > 4096:
                stale_keys = [k for k, v in self._buckets.items() if not v or v[-1] <= cutoff]
                for k in stale_keys:
                    del self._buckets[k]
            return True, 0


class StalePolicy:
    """Per-source stale threshold policy supporting fixed seconds and day/night windows."""

    DAY_NIGHT_RE = re.compile(r"^day=(\d{1,2})-(\d{1,2}):(\d+),night=(\d+)$")

    def __init__(self, default_seconds: int, tz_offset_hours: float = 8.0, rules_str: str = ""):
        self.default_seconds = max(60, int(default_seconds))
        self.tz = timezone(timedelta(hours=float(tz_offset_hours)))
        self.fixed_rules: dict[str, int] = {}
        self.day_night_rules: dict[str, tuple[int, int, int, int]] = {}
        if rules_str.strip():
            self._parse_rules(rules_str)

    def _parse_rules(self, rules_str: str) -> None:
        for raw_entry in rules_str.split(";"):
            entry = raw_entry.strip()
            if not entry:
                continue
            if ":" not in entry:
                raise RuntimeError(f"Invalid RELAY_SOURCE_STALE_RULES entry: {entry!r}")
            src, spec = entry.split(":", 1)
            src = src.strip().lower()
            spec = spec.strip()
            if not SOURCE_RE.match(src):
                raise RuntimeError(f"Invalid source name in RELAY_SOURCE_STALE_RULES: {src!r}")
            if spec.isdigit():
                self.fixed_rules[src] = max(60, int(spec))
                continue
            m = self.DAY_NIGHT_RE.match(spec)
            if not m:
                raise RuntimeError(
                    f"Invalid stale spec for '{src}': {spec!r}. "
                    "Expected '<seconds>' or 'day=<start>-<end>:<daySec>,night=<nightSec>'"
                )
            start_h, end_h, day_sec, night_sec = int(m.group(1)), int(m.group(2)), int(m.group(3)), int(m.group(4))
            if not (0 <= start_h <= 23 and 1 <= end_h <= 24 and start_h != end_h):
                raise RuntimeError(f"Invalid day hour range '{start_h}-{end_h}' for '{src}'")
            self.day_night_rules[src] = (start_h, end_h, max(60, day_sec), max(60, night_sec))

    def threshold_for(self, source: str, now_unix: float | None = None) -> int:
        if source in self.day_night_rules:
            start_h, end_h, day_sec, night_sec = self.day_night_rules[source]
            dt = datetime.fromtimestamp(time.time() if now_unix is None else now_unix, tz=self.tz)
            h = dt.hour
            if start_h < end_h:
                is_day = start_h <= h < end_h
            else:
                # Overnight window e.g. 22-06
                is_day = h >= start_h or h < end_h
            return day_sec if is_day else night_sec
        if source in self.fixed_rules:
            return self.fixed_rules[source]
        return self.default_seconds


class RelayStore:
    def __init__(self, data_dir: Path, history_limit: int, stale_policy: StalePolicy):
        self.data_dir = data_dir
        self.latest_dir = data_dir / "latest"
        self.history_dir = data_dir / "history"
        self.history_limit = max(1, history_limit)
        self.stale_policy = stale_policy
        self._lock = threading.Lock()
        self.latest_dir.mkdir(parents=True, exist_ok=True)
        self.history_dir.mkdir(parents=True, exist_ok=True)

    @staticmethod
    def _atomic_write_json(target: Path, obj: dict[str, Any]) -> None:
        target.parent.mkdir(parents=True, exist_ok=True)
        encoded = (json.dumps(obj, ensure_ascii=False, separators=(",", ":")) + "\n").encode("utf-8")
        fd, tmp_name = tempfile.mkstemp(prefix=".tmp-", suffix=".json", dir=str(target.parent))
        tmp_path = Path(tmp_name)
        try:
            with os.fdopen(fd, "wb") as f:
                f.write(encoded)
                f.flush()
                os.fsync(f.fileno())
            try:
                os.chmod(tmp_path, 0o600)
            except OSError:
                pass
            os.replace(tmp_path, target)
        except Exception:
            try:
                tmp_path.unlink(missing_ok=True)
            except OSError:
                pass
            raise

    def put(self, source: str, normalized_data: dict[str, Any]) -> dict[str, Any]:
        now = time.time()
        received_iso = utc_now_iso(now)
        record = {
            "source": source,
            "receivedAt": received_iso,
            "receivedAtUnix": round(now, 3),
            "data": normalized_data,
        }
        with self._lock:
            self._atomic_write_json(self.latest_dir / f"{source}.json", record)
            src_hist_dir = self.history_dir / source
            stamp = datetime.fromtimestamp(now, tz=timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
            self._atomic_write_json(src_hist_dir / f"{stamp}.json", record)
            # Prune older history files
            files = sorted(src_hist_dir.glob("*.json"))
            excess = len(files) - self.history_limit
            if excess > 0:
                for old_file in files[:excess]:
                    try:
                        old_file.unlink()
                    except OSError:
                        pass
        return self._format_read_envelope(record, now)

    def _format_read_envelope(self, record: dict[str, Any], now: float) -> dict[str, Any]:
        src = record["source"]
        threshold = self.stale_policy.threshold_for(src, now)
        ts = float(record.get("receivedAtUnix", 0.0))
        age = max(0, int(now - ts)) if ts > 0 else threshold + 1
        return {
            "source": src,
            "receivedAt": record["receivedAt"],
            "ageSeconds": age,
            "stale": age > threshold,
            "staleThresholdSeconds": threshold,
            "data": record["data"],
        }

    def get(self, source: str, now: float | None = None) -> dict[str, Any] | None:
        path = self.latest_dir / f"{source}.json"
        if not path.is_file():
            return None
        record = json.loads(path.read_text(encoding="utf-8"))
        return self._format_read_envelope(record, time.time() if now is None else now)

    def summary(self, now: float | None = None) -> dict[str, Any]:
        now_ts = time.time() if now is None else now
        sources: dict[str, Any] = {}
        stale_sources: list[str] = []
        if self.latest_dir.is_dir():
            for p in sorted(self.latest_dir.glob("*.json")):
                src = p.stem
                if not SOURCE_RE.match(src):
                    continue
                try:
                    record = json.loads(p.read_text(encoding="utf-8"))
                    env = self._format_read_envelope(record, now_ts)
                    sources[src] = env
                    if env["stale"]:
                        stale_sources.append(src)
                except Exception:
                    continue
        return {
            "generatedAt": utc_now_iso(now_ts),
            "staleThresholdSeconds": self.stale_policy.default_seconds,
            "count": len(sources),
            "staleSources": stale_sources,
            "sources": sources,
        }


class RelayConfig:
    def __init__(self) -> None:
        self.bind = os.environ.get("RELAY_BIND", "127.0.0.1").strip() or "127.0.0.1"
        self.port = int(os.environ.get("RELAY_PORT", "8787"))
        self.data_dir = Path(os.environ.get("RELAY_DATA_DIR", "/var/lib/usage-relay"))
        self.log_file = os.environ.get("RELAY_LOG_FILE", "").strip()
        self.read_key = os.environ.get("RELAY_READ_KEY", "").strip()
        self.write_key = os.environ.get("RELAY_WRITE_KEY", "").strip()
        self.stale_seconds = int(os.environ.get("RELAY_STALE_SECONDS", "7200"))
        self.tz_offset_hours = float(os.environ.get("RELAY_TZ_OFFSET_HOURS", "8"))
        self.source_stale_rules = os.environ.get(
            "RELAY_SOURCE_STALE_RULES",
            "muse:day=12-24:900,night=6000",
        ).strip()
        self.stale_policy = StalePolicy(self.stale_seconds, self.tz_offset_hours, self.source_stale_rules)
        self.history_limit = int(os.environ.get("RELAY_HISTORY_LIMIT", "50"))
        self.max_body_bytes = int(os.environ.get("RELAY_MAX_BODY_BYTES", "65536"))
        self.read_rpm = int(os.environ.get("RELAY_READ_RPM", "60"))
        self.write_rpm = int(os.environ.get("RELAY_WRITE_RPM", "30"))
        self.trust_proxy_loopback = os.environ.get("RELAY_TRUST_PROXY_LOOPBACK", "1").strip() != "0"

        if len(self.read_key) < 24 or len(self.write_key) < 24:
            raise RuntimeError("RELAY_READ_KEY and RELAY_WRITE_KEY must be set and >= 24 characters")
        if hmac.compare_digest(self.read_key, self.write_key):
            raise RuntimeError("RELAY_READ_KEY and RELAY_WRITE_KEY must be distinct keys")


class RelayHTTPServer(ThreadingHTTPServer):
    allow_reuse_address = True
    daemon_threads = True

    def __init__(self, server_address: tuple[str, int], config: RelayConfig, store: RelayStore, limiter: SlidingWindowRateLimiter, logger: logging.Logger):
        self.config = config
        self.store = store
        self.limiter = limiter
        self.logger = logger
        super().__init__(server_address, RelayRequestHandler)


class RelayRequestHandler(BaseHTTPRequestHandler):
    server: RelayHTTPServer  # type: ignore[assignment]
    protocol_version = "HTTP/1.1"

    def log_message(self, format: str, *args: Any) -> None:
        # Suppress default stderr logger so we control formatting and ensure no secrets are logged
        return

    def _client_ip(self) -> str:
        peer = self.client_address[0] if self.client_address else "unknown"
        if self.server.config.trust_proxy_loopback and peer in ("127.0.0.1", "::1"):
            cf_ip = (self.headers.get("CF-Connecting-IP") or "").strip()
            if cf_ip:
                return cf_ip[:64]
            xff = (self.headers.get("X-Forwarded-For") or "").strip()
            if xff:
                return xff.split(",")[0].strip()[:64]
        return peer

    def _send_json(self, status: int, payload: dict[str, Any], extra_headers: dict[str, str] | None = None) -> None:
        body = (json.dumps(payload, ensure_ascii=False, separators=(",", ":")) + "\n").encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("X-Frame-Options", "DENY")
        if extra_headers:
            for k, v in extra_headers.items():
                self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def _log(self, level: int, status: int, path: str, note: str = "") -> None:
        ip = self._client_ip()
        msg = f"{ip} {self.command} {path} -> {status}"
        if note:
            msg += f" ({note})"
        self.server.logger.log(level, msg)

    def _check_bearer(self, expected_key: str) -> bool:
        auth = self.headers.get("Authorization")
        if not auth or not auth.startswith("Bearer "):
            return False
        token = auth[7:].strip()
        if not token:
            return False
        return hmac.compare_digest(token.encode("utf-8"), expected_key.encode("utf-8"))

    def _check_rate(self, bucket: str, path: str) -> bool:
        ok, retry = self.server.limiter.allow(self._client_ip(), bucket)
        if not ok:
            self._log(logging.WARNING, 429, path, f"rate_limited:{bucket}")
            self._send_json(429, {"error": "rate_limited", "retryAfterSeconds": retry}, {"Retry-After": str(retry)})
            return False
        return True

    def _parse_source_path(self, path: str) -> str | None:
        prefix = "/api/v1/usage/"
        if not path.startswith(prefix):
            return None
        source = path[len(prefix):]
        if not SOURCE_RE.match(source):
            return ""
        return source

    def do_GET(self) -> None:
        path = urlparse(self.path).path

        if path == "/healthz":
            self._send_json(200, {"status": "ok"})
            return

        if not self._check_rate("read", path):
            return

        if not self._check_bearer(self.server.config.read_key):
            self._log(logging.WARNING, 401, path, "unauthorized_read")
            self._send_json(401, {"error": "unauthorized"}, {"WWW-Authenticate": "Bearer"})
            return

        if path == "/api/v1/summary":
            data = self.server.store.summary()
            self._log(logging.INFO, 200, path, f"count={data['count']}")
            self._send_json(200, data)
            return

        src = self._parse_source_path(path)
        if src is None:
            self._log(logging.INFO, 404, path, "route_not_found")
            self._send_json(404, {"error": "not_found"})
            return
        if src == "":
            self._log(logging.WARNING, 400, path, "invalid_source_name")
            self._send_json(400, {"error": "invalid_source", "message": "Source must match ^[a-z0-9][a-z0-9-]{0,31}$"})
            return

        result = self.server.store.get(src)
        if result is None:
            self._log(logging.INFO, 404, path, "source_not_found")
            self._send_json(404, {"error": "not_found"})
            return

        self._log(logging.INFO, 200, path, f"age={result['ageSeconds']}s stale={result['stale']}")
        self._send_json(200, result)

    def do_PUT(self) -> None:
        path = urlparse(self.path).path

        if not self._check_rate("write", path):
            return

        if not self._check_bearer(self.server.config.write_key):
            self._log(logging.WARNING, 401, path, "unauthorized_write")
            self._send_json(401, {"error": "unauthorized"}, {"WWW-Authenticate": "Bearer"})
            return

        src = self._parse_source_path(path)
        if src is None:
            self._log(logging.INFO, 404, path, "route_not_found")
            self._send_json(404, {"error": "not_found"})
            return
        if src == "":
            self._log(logging.WARNING, 400, path, "invalid_source_name")
            self._send_json(400, {"error": "invalid_source", "message": "Source must match ^[a-z0-9][a-z0-9-]{0,31}$"})
            return

        ctype = (self.headers.get("Content-Type") or "").split(";")[0].strip().lower()
        if ctype != "application/json":
            self._log(logging.WARNING, 415, path, f"bad_content_type:{ctype or 'missing'}")
            self._send_json(415, {"error": "unsupported_media_type", "message": "Content-Type must be application/json"})
            return

        cl_hdr = self.headers.get("Content-Length")
        if cl_hdr is None:
            self._log(logging.WARNING, 411, path, "missing_content_length")
            self._send_json(411, {"error": "length_required"})
            return
        try:
            length = int(cl_hdr)
        except ValueError:
            self._log(logging.WARNING, 400, path, "invalid_content_length")
            self._send_json(400, {"error": "invalid_content_length"})
            return
        if length <= 0:
            self._log(logging.WARNING, 400, path, "empty_body")
            self._send_json(400, {"error": "empty_body"})
            return
        if length > self.server.config.max_body_bytes:
            self._log(logging.WARNING, 413, path, f"body_too_large:{length}")
            self._send_json(413, {"error": "payload_too_large", "maxBytes": self.server.config.max_body_bytes})
            return

        raw = self.rfile.read(length)
        try:
            payload = json.loads(raw.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError):
            self._log(logging.WARNING, 400, path, "invalid_json")
            self._send_json(400, {"error": "invalid_json"})
            return

        try:
            normalized = validate_payload(src, payload)
        except ValidationError as exc:
            self._log(logging.WARNING, 400, path, f"validation_failed:{exc.code}")
            self._send_json(400, {"error": exc.code, "message": exc.message})
            return

        try:
            saved = self.server.store.put(src, normalized)
        except Exception:
            self._log(logging.ERROR, 500, path, "storage_error")
            self._send_json(500, {"error": "internal_error"})
            return

        self._log(logging.INFO, 200, path, f"items={len(normalized['items'])}")
        self._send_json(200, saved)

    def do_POST(self) -> None:
        self._send_json(405, {"error": "method_not_allowed"})

    def do_DELETE(self) -> None:
        self._send_json(405, {"error": "method_not_allowed"})


def setup_logger(log_file: str) -> logging.Logger:
    logger = logging.getLogger("usage-relay")
    logger.setLevel(logging.INFO)
    logger.handlers.clear()
    fmt = logging.Formatter("%(asctime)sZ %(levelname)s %(message)s", datefmt="%Y-%m-%dT%H:%M:%S")
    fmt.converter = time.gmtime

    sh = logging.StreamHandler(sys.stdout)
    sh.setFormatter(fmt)
    logger.addHandler(sh)

    if log_file:
        lp = Path(log_file)
        lp.parent.mkdir(parents=True, exist_ok=True)
        fh = RotatingFileHandler(lp, maxBytes=2 * 1024 * 1024, backupCount=5, encoding="utf-8")
        fh.setFormatter(fmt)
        logger.addHandler(fh)
    return logger


def create_server(config: RelayConfig) -> RelayHTTPServer:
    logger = setup_logger(config.log_file)
    store = RelayStore(config.data_dir, config.history_limit, config.stale_policy)
    limiter = SlidingWindowRateLimiter(config.read_rpm, config.write_rpm)
    return RelayHTTPServer((config.bind, config.port), config, store, limiter, logger)


def main() -> int:
    env_file = os.environ.get("RELAY_ENV_FILE", "")
    if not env_file and Path("/etc/usage-relay/relay.env").is_file():
        env_file = "/etc/usage-relay/relay.env"
    load_env_file(env_file)

    try:
        config = RelayConfig()
    except Exception as exc:
        print(f"[usage-relay] configuration error: {exc}", file=sys.stderr)
        return 2

    httpd = create_server(config)
    httpd.logger.info(
        f"listening on {config.bind}:{config.port} data_dir={config.data_dir} "
        f"stale_default={config.stale_seconds}s tz=UTC{config.tz_offset_hours:+g} "
        f"rules='{config.source_stale_rules}' history={config.history_limit}"
    )

    def _handle_signal(signum: int, _frame: Any) -> None:
        httpd.logger.info(f"received signal {signum}, shutting down")
        threading.Thread(target=httpd.shutdown, daemon=True).start()

    signal.signal(signal.SIGTERM, _handle_signal)
    signal.signal(signal.SIGINT, _handle_signal)

    try:
        httpd.serve_forever(poll_interval=0.5)
    finally:
        httpd.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
