#!/usr/bin/env python3
"""Automated tests for UsageWidget Relay Server (zero external dependencies)."""

from __future__ import annotations

import json
import os
from pathlib import Path
import tempfile
import threading
import time
import unittest
from urllib import error, request

import server


class RelayServerTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.data_dir = Path(self.tmp.name) / "data"
        self.log_file = Path(self.tmp.name) / "relay.log"
        self.read_key = "R_" + "a" * 34
        self.write_key = "W_" + "b" * 34

        env_backup = dict(os.environ)
        self.addCleanup(self._restore_env, env_backup)
        os.environ.update(
            {
                "RELAY_BIND": "127.0.0.1",
                "RELAY_PORT": "0",
                "RELAY_DATA_DIR": str(self.data_dir),
                "RELAY_LOG_FILE": str(self.log_file),
                "RELAY_READ_KEY": self.read_key,
                "RELAY_WRITE_KEY": self.write_key,
                "RELAY_STALE_SECONDS": "60",
                "RELAY_HISTORY_LIMIT": "5",
                "RELAY_MAX_BODY_BYTES": "4096",
                "RELAY_READ_RPM": "100",
                "RELAY_WRITE_RPM": "100",
            }
        )
        cfg = server.RelayConfig()
        self.httpd = server.create_server(cfg)
        self.port = self.httpd.server_address[1]
        self.base = f"http://127.0.0.1:{self.port}"
        self.thread = threading.Thread(target=self.httpd.serve_forever, kwargs={"poll_interval": 0.05}, daemon=True)
        self.thread.start()

    def tearDown(self) -> None:
        self.httpd.shutdown()
        self.httpd.server_close()
        self.thread.join(timeout=3)
        for h in list(self.httpd.logger.handlers):
            h.close()
            self.httpd.logger.removeHandler(h)
        self.tmp.cleanup()

    @staticmethod
    def _restore_env(old: dict[str, str]) -> None:
        os.environ.clear()
        os.environ.update(old)

    def _req(
        self,
        method: str,
        path: str,
        body: bytes | dict | None = None,
        token: str | None = None,
        content_type: str | None = "application/json",
        extra_headers: dict[str, str] | None = None,
    ) -> tuple[int, dict]:
        headers: dict[str, str] = {}
        if token is not None:
            headers["Authorization"] = f"Bearer {token}"
        data: bytes | None = None
        if body is not None:
            if isinstance(body, dict):
                data = json.dumps(body).encode("utf-8")
            else:
                data = body
            if content_type:
                headers["Content-Type"] = content_type
        if extra_headers:
            headers.update(extra_headers)
        req = request.Request(self.base + path, data=data, headers=headers, method=method)
        try:
            with request.urlopen(req, timeout=5) as resp:
                return resp.status, json.loads(resp.read().decode("utf-8"))
        except error.HTTPError as e:
            raw = e.read().decode("utf-8")
            return e.code, json.loads(raw)

    def test_healthz_no_auth(self) -> None:
        code, body = self._req("GET", "/healthz")
        self.assertEqual(code, 200)
        self.assertEqual(body, {"status": "ok"})

    def test_auth_separation_and_rejection(self) -> None:
        # Missing key
        self.assertEqual(self._req("GET", "/api/v1/summary")[0], 401)
        self.assertEqual(self._req("PUT", "/api/v1/usage/muse", {"weekly": {"remainingPercent": 50}})[0], 401)
        # Wrong key
        self.assertEqual(self._req("GET", "/api/v1/summary", token="wrong")[0], 401)
        # Read key cannot write
        self.assertEqual(
            self._req("PUT", "/api/v1/usage/muse", {"weekly": {"remainingPercent": 50}}, token=self.read_key)[0],
            401,
        )
        # Write key cannot read
        self.assertEqual(self._req("GET", "/api/v1/summary", token=self.write_key)[0], 401)

    def test_legacy_muse_format_normalized_and_readable(self) -> None:
        muse_payload = {
            "plan": "free",
            "usedPercent": 75,
            "remainingPercent": 25,
            "weeklyReset": "2026-12-30T01:41:00+08:00",
            "weekly": {"usedPercent": 75, "remainingPercent": 25, "reset": "2026-12-30T01:41:00+08:00"},
            "permanent": {"usedPercent": 0, "remainingPercent": 100, "remainingTokens": 4000000000},
        }
        code, saved = self._req("PUT", "/api/v1/usage/muse", muse_payload, token=self.write_key)
        self.assertEqual(code, 200)
        self.assertEqual(saved["source"], "muse")
        self.assertFalse(saved["stale"])
        self.assertEqual(saved["data"]["plan"], "free")
        self.assertEqual(len(saved["data"]["items"]), 2)
        self.assertEqual(saved["data"]["items"][0]["remainingPercent"], 25.0)
        self.assertEqual(saved["data"]["items"][0]["resetAt"], "2026-12-30T01:41:00+08:00")
        self.assertEqual(saved["data"]["items"][1]["remainingTokens"], 4000000000)

        code, fetched = self._req("GET", "/api/v1/usage/muse", token=self.read_key)
        self.assertEqual(code, 200)
        self.assertEqual(fetched["data"]["items"][0]["id"], "weekly")
        self.assertIn("ageSeconds", fetched)
        self.assertFalse(fetched["stale"])

        # Human-readable Muse reset format e.g. "Dec 30 at 1:41 AM HKT"
        muse_human = {
            "plan": "free",
            "usedPercent": 76,
            "remainingPercent": 24,
            "weeklyReset": "Dec 30 at 1:41 AM HKT",
            "weekly": {"usedPercent": 76, "remainingPercent": 24, "reset": "Dec 30 at 1:41 AM HKT"},
            "permanent": {"usedPercent": 0, "remainingPercent": 100, "remainingTokens": 4000000000},
        }
        code, saved2 = self._req("PUT", "/api/v1/usage/muse", muse_human, token=self.write_key)
        self.assertEqual(code, 200)
        self.assertTrue(saved2["data"]["items"][0]["resetAt"].endswith("-12-30T01:41:00+08:00"))

    def test_unified_codex_and_deepseek_and_summary(self) -> None:
        codex_payload = {
            "schemaVersion": 1,
            "source": "codex",
            "plan": "plus",
            "updatedAt": "2026-12-27T05:15:00Z",
            "items": [
                {"id": "5h", "label": "5小时", "labelEn": "5h", "remainingPercent": 92.5, "resetAt": "2026-12-27T10:00:00Z"},
                {"id": "weekly", "label": "每周", "labelEn": "Weekly", "usedPercent": 30, "resetAt": "2026-12-31T00:00:00Z"},
            ],
        }
        code, resp = self._req("PUT", "/api/v1/usage/codex", codex_payload, token=self.write_key)
        self.assertEqual(code, 200)
        self.assertEqual(resp["data"]["items"][1]["remainingPercent"], 70.0)

        ds_payload = {
            "schemaVersion": 1,
            "source": "deepseek",
            "status": "Available",
            "items": [
                {
                    "id": "balance-cny",
                    "label": "余额",
                    "labelEn": "Balance",
                    "kind": "balance",
                    "currency": "CNY",
                    "balance": 110.5,
                    "grantedBalance": 10.5,
                    "toppedUpBalance": 100.0,
                    "available": True,
                }
            ],
        }
        self.assertEqual(self._req("PUT", "/api/v1/usage/deepseek", ds_payload, token=self.write_key)[0], 200)

        code, summary = self._req("GET", "/api/v1/summary", token=self.read_key)
        self.assertEqual(code, 200)
        self.assertEqual(summary["count"], 2)
        self.assertIn("codex", summary["sources"])
        self.assertIn("deepseek", summary["sources"])
        self.assertEqual(summary["staleSources"], [])

    def test_path_traversal_and_invalid_source(self) -> None:
        for bad in ["../etc", "Muse", "a_b", "a.b", "-bad", "a" * 40]:
            code, _ = self._req("GET", f"/api/v1/usage/{bad}", token=self.read_key)
            self.assertEqual(code, 400, f"expected 400 for {bad}")

    def test_reject_unknown_and_sensitive_fields(self) -> None:
        # Unknown key rejected by strict allowlist
        bad1 = {
            "schemaVersion": 1,
            "apiKey": "sk-test1234567890abcdef",
            "items": [{"label": "5h", "remainingPercent": 80}],
        }
        code, body = self._req("PUT", "/api/v1/usage/codex", bad1, token=self.write_key)
        self.assertEqual(code, 400)
        self.assertEqual(body["error"], "unknown_field")

        # Sensitive pattern inside allowed string field rejected
        bad2 = {
            "schemaVersion": 1,
            "plan": "user@example.com",
            "items": [{"label": "5h", "remainingPercent": 80}],
        }
        code, body = self._req("PUT", "/api/v1/usage/codex", bad2, token=self.write_key)
        self.assertEqual(code, 400)
        self.assertEqual(body["error"], "sensitive_content_rejected")

        bad3 = {
            "schemaVersion": 1,
            "plan": "sk-proj1234567890abcdef",
            "items": [{"label": "5h", "remainingPercent": 80}],
        }
        code, body = self._req("PUT", "/api/v1/usage/codex", bad3, token=self.write_key)
        self.assertEqual(code, 400)
        self.assertEqual(body["error"], "sensitive_content_rejected")

    def test_size_limit_and_content_type(self) -> None:
        # Bad content type
        code, _ = self._req("PUT", "/api/v1/usage/codex", b'{"items":[]}', token=self.write_key, content_type="text/plain")
        self.assertEqual(code, 415)
        # Too large
        big = b'{"plan":"' + b"x" * 5000 + b'","items":[{"label":"a","remainingPercent":10}]}'
        code, body = self._req("PUT", "/api/v1/usage/codex", big, token=self.write_key)
        self.assertEqual(code, 413)
        self.assertEqual(body["error"], "payload_too_large")

    def test_history_pruning_and_stale_detection(self) -> None:
        for i in range(8):
            payload = {"schemaVersion": 1, "items": [{"label": "5h", "remainingPercent": 100 - i}]}
            self.assertEqual(self._req("PUT", "/api/v1/usage/codex", payload, token=self.write_key)[0], 200)
            time.sleep(0.005)
        hist_files = list((self.data_dir / "history" / "codex").glob("*.json"))
        self.assertEqual(len(hist_files), 5)

        # Simulate stale timestamp in latest file
        latest = self.data_dir / "latest" / "codex.json"
        rec = json.loads(latest.read_text(encoding="utf-8"))
        rec["receivedAtUnix"] = time.time() - 120
        latest.write_text(json.dumps(rec), encoding="utf-8")

        code, fetched = self._req("GET", "/api/v1/usage/codex", token=self.read_key)
        self.assertEqual(code, 200)
        self.assertTrue(fetched["stale"])
        self.assertGreaterEqual(fetched["ageSeconds"], 119)

    def test_rate_limiting_and_no_secret_in_logs(self) -> None:
        self.httpd.limiter.read_rpm = 2
        self.assertEqual(self._req("GET", "/api/v1/summary", token=self.read_key, extra_headers={"CF-Connecting-IP": "198.51.100.9"})[0], 200)
        self.assertEqual(self._req("GET", "/api/v1/summary", token=self.read_key, extra_headers={"CF-Connecting-IP": "198.51.100.9"})[0], 200)
        code, body = self._req("GET", "/api/v1/summary", token=self.read_key, extra_headers={"CF-Connecting-IP": "198.51.100.9"})
        self.assertEqual(code, 429)
        self.assertEqual(body["error"], "rate_limited")

        # Verify keys never appear in logs
        log_text = self.log_file.read_text(encoding="utf-8")
        self.assertNotIn(self.read_key, log_text)
        self.assertNotIn(self.write_key, log_text)

    def test_per_source_and_day_night_stale_policy(self) -> None:
        from datetime import datetime, timedelta, timezone

        tz8 = timezone(timedelta(hours=8))
        policy = server.StalePolicy(
            default_seconds=7200,
            tz_offset_hours=8,
            rules_str="muse:day=12-24:900,night=6000;codex:1800",
        )
        t_night_start = datetime(2026, 12, 27, 0, 0, 0, tzinfo=tz8).timestamp()
        t_night_end = datetime(2026, 12, 27, 11, 59, 59, tzinfo=tz8).timestamp()
        t_day_start = datetime(2026, 12, 27, 12, 0, 0, tzinfo=tz8).timestamp()
        t_day_end = datetime(2026, 12, 27, 23, 59, 59, tzinfo=tz8).timestamp()

        self.assertEqual(policy.threshold_for("muse", t_night_start), 6000)
        self.assertEqual(policy.threshold_for("muse", t_night_end), 6000)
        self.assertEqual(policy.threshold_for("muse", t_day_start), 900)
        self.assertEqual(policy.threshold_for("muse", t_day_end), 900)
        self.assertEqual(policy.threshold_for("codex", t_day_start), 1800)
        self.assertEqual(policy.threshold_for("deepseek", t_day_start), 7200)

        # Verify store summary with mixed per-source thresholds at daytime 13:00 UTC+8
        store = server.RelayStore(self.data_dir / "policy_test", 5, policy)
        store.put("muse", {"schemaVersion": 1, "source": "muse", "items": [{"label": "每周", "remainingPercent": 50}]})
        store.put("codex", {"schemaVersion": 1, "source": "codex", "items": [{"label": "5小时", "remainingPercent": 80}]})

        t_day_13 = datetime(2026, 12, 27, 13, 0, 0, tzinfo=tz8).timestamp()
        t_night_03 = datetime(2026, 12, 27, 3, 0, 0, tzinfo=tz8).timestamp()

        # Both updated 1000s before 13:00 -> muse (>900s) is stale, codex (<1800s) is fresh
        for s in ("muse", "codex"):
            p = store.latest_dir / f"{s}.json"
            rec = json.loads(p.read_text(encoding="utf-8"))
            rec["receivedAtUnix"] = t_day_13 - 1000
            p.write_text(json.dumps(rec), encoding="utf-8")
        summary_day = store.summary(now=t_day_13)
        self.assertTrue(summary_day["sources"]["muse"]["stale"])
        self.assertEqual(summary_day["sources"]["muse"]["staleThresholdSeconds"], 900)
        self.assertFalse(summary_day["sources"]["codex"]["stale"])
        self.assertEqual(summary_day["sources"]["codex"]["staleThresholdSeconds"], 1800)
        self.assertEqual(summary_day["staleSources"], ["muse"])

        # At 03:00 UTC+8, muse updated 5000s ago (<6000s) is fresh; updated 6100s ago (>6000s) is stale
        p_muse = store.latest_dir / "muse.json"
        rec = json.loads(p_muse.read_text(encoding="utf-8"))
        rec["receivedAtUnix"] = t_night_03 - 5000
        p_muse.write_text(json.dumps(rec), encoding="utf-8")
        self.assertFalse(store.get("muse", now=t_night_03)["stale"])
        self.assertEqual(store.get("muse", now=t_night_03)["staleThresholdSeconds"], 6000)

        rec["receivedAtUnix"] = t_night_03 - 6100
        p_muse.write_text(json.dumps(rec), encoding="utf-8")
        self.assertTrue(store.get("muse", now=t_night_03)["stale"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
