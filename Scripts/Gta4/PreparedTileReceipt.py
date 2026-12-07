"""Validate that a saved detail mesh was prepared from the current source file."""
import json
from datetime import datetime, timezone


def matches_prepared_detail(source, package, receipt):
    try:
        data = json.loads(receipt.read_text(encoding="utf-8-sig"))
        source_stat = source.stat()
        package_stat = package.stat()
        recorded = datetime.fromisoformat(data["sourceWriteUtc"])
        if recorded.tzinfo is None:
            return False
        actual = datetime.fromtimestamp(source_stat.st_mtime, timezone.utc)
        # PowerShell records 100 ns precision; Python datetime rounds to a microsecond.
        same_write = abs((actual - recorded).total_seconds()) <= 0.000001
        return (data["name"] == source.stem == package.stem and same_write
                and data["sourceBytes"] == source_stat.st_size
                and data["packageBytes"] == package_stat.st_size and package_stat.st_size > 0)
    except (OSError, ValueError, KeyError, TypeError):
        return False
