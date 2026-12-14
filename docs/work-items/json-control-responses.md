# JSON Control Responses

- **Type:** Feature
- **Status:** Not implemented
- **Priority:** Medium
- **Components:** control socket, `niuchaczctl`

## Problem

Status, workers, Work Manager, and telemetry responses are text-only. Automation needs a stable machine-readable output.

## Requirements

- support `--json` for status and list commands;
- use a stable top-level response structure;
- escape all names and strings correctly;
- keep text mode backward-compatible;
- use a single JSON error structure;
- avoid mixed text and JSON output;
- set a meaningful CLI exit code for invalid JSON or daemon errors.

Suggested status response:

```json
{
  "ok": true,
  "command": "status",
  "daemon": {
    "state": "running",
    "pid": 63038
  },
  "workers": {
    "active": 2,
    "minimum": 2,
    "maximum": 4
  },
  "ring_buffer_bytes": 536870912,
  "registered_work_types": 1,
  "telemetry_available": true
}
```

## Acceptance Criteria

- JSON is syntactically valid in success and error cases;
- names containing quotes or control characters are escaped;
- worker PIDs and state fields use JSON numbers and strings correctly;
- text output remains available;
- `--json` position is accepted consistently;
- JSON mode does not depend on `jq` for control-only commands.

## Tests

- ping JSON;
- status JSON;
- workers JSON;
- workmgr JSON;
- unknown command JSON;
- permission denied JSON;
- malformed daemon response;
- JSON encoding of unusual names;
- JSON output size limit;
- CLI exit codes.
