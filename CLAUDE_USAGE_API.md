# Claude Usage API

Endpoint และวิธีดึง OAuth token สำหรับเช็ค usage ของ Claude Max/Pro subscription

---

## Endpoint

```
GET https://api.anthropic.com/api/oauth/usage
```

### Headers

```
Authorization: Bearer <accessToken>
anthropic-beta: oauth-2025-04-20
```

### Response

```json
{
  "five_hour": {
    "utilization": 16.0,
    "resets_at": "2026-05-19T08:09:59.915380+00:00"
  },
  "seven_day": {
    "utilization": 33.0,
    "resets_at": "2026-05-22T08:00:00.915406+00:00"
  },
  "seven_day_omelette": {
    "utilization": 14.0,
    "resets_at": "2026-05-22T08:00:00.915423+00:00"
  },
  "extra_usage": {
    "is_enabled": false,
    "monthly_limit": null,
    "used_credits": null,
    "utilization": null
  }
}
```

### Field mapping

| Field | แสดงใน UI ว่า |
|---|---|
| `five_hour.utilization` | Current Session (%) |
| `five_hour.resets_at` | Session reset time |
| `seven_day.utilization` | Weekly — All models (%) |
| `seven_day.resets_at` | Weekly reset time |
| `seven_day_omelette.utilization` | Weekly — Claude Design (%) |
| `extra_usage` | Pay-as-you-go credit |

> **หมายเหตุ:** endpoint นี้ไม่ได้ official — Anthropic อาจเปลี่ยนแปลงหรือปิดได้ตลอดเวลา

---

## วิธีดึง OAuth Token

Token ถูกเก็บใน **macOS Keychain** โดย Claude Code โดยอัตโนมัติตอน login

### macOS Keychain (ทำบน Mac)

```bash
security find-generic-password -s "Claude Code-credentials" -w
```

Output เป็น JSON ดึง `accessToken` ด้วย:

```bash
security find-generic-password -s "Claude Code-credentials" -w | \
  python3 -c "import json,sys; d=json.load(sys.stdin); print(d['claudeAiOauth']['accessToken'])"
```

Token มี prefix `sk-ant-oat01-...`

### ตำแหน่งของ credentials

Claude Code เก็บ credentials ไว้ใน macOS Keychain ภายใต้ชื่อ service:

```
Claude Code-credentials
```

บน Linux/Windows อาจอยู่ที่ `~/.claude/.credentials.json` แทน:

```bash
cat ~/.claude/.credentials.json | python3 -c \
  "import json,sys; d=json.load(sys.stdin); print(d['claudeAiOauth']['accessToken'])"
```

---

## ทดสอบด้วย curl

```bash
TOKEN=$(security find-generic-password -s "Claude Code-credentials" -w | \
  python3 -c "import json,sys; d=json.load(sys.stdin); print(d['claudeAiOauth']['accessToken'])")

curl -s "https://api.anthropic.com/api/oauth/usage" \
  -H "Authorization: Bearer $TOKEN" \
  -H "anthropic-beta: oauth-2025-04-20" | python3 -m json.tool
```

---

## Token Expiry

- Access token หมดอายุตามปกติของ OAuth
- Claude Code จะ refresh token อัตโนมัติเมื่อใช้งาน CLI
- ถ้าได้ 401 ให้รัน `claude` แล้วดึง token ใหม่
