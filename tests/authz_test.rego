package zerotrust.authz_test

import data.zerotrust.authz.decision

fixture := {
    "subject": {
        "role": "employee",
        "auth_level": 1,
        "allowed_device_ids": ["test-device"],
        "account_expires_at": 0,
        "organization_unit": "unit-a",
        "assigned_tasks": ["internal-a"],
    },
    "device": {"id": "test-device", "key_verified": true, "ip_verified": true},
    "context": {"location_id": "secure-zone"},
    "resource": {"id": "internal_document"},
    "action": "read",
}

registered_devices := {"test-device": {
    "registered": true,
    "lifecycle_status": "ACTIVE",
    "location_id": "secure-zone",
    "trust_level": 5,
}}

blocked_devices := object.union(registered_devices, {"test-device": {"lifecycle_status": "BLOCKED"}})

test_expired_account_takes_precedence_over_ip_denial if {
    request := object.union(fixture, {
        "subject": {"account_expires_at": 1},
        "device": {"ip_verified": false},
    })
    result := decision with input as request with data.devices as registered_devices
    result.effect == "DENY"
    result.reason_code == "ACCOUNT_EXPIRED"
}

test_blocked_registered_device_cannot_be_permitted if {
    result := decision with input as fixture with data.devices as blocked_devices
    result.effect == "DENY"
    result.reason_code == "DEVICE_BLOCKED"
}

test_blocked_device_takes_precedence_over_invalid_key if {
    request := object.union(fixture, {"device": {"key_verified": false}})
    result := decision with input as request with data.devices as blocked_devices
    result.effect == "DENY"
    result.reason_code == "DEVICE_BLOCKED"
}

test_active_registered_device_can_read if {
    result := decision with input as fixture with data.devices as registered_devices
    result.effect == "PERMIT"
}

test_active_account_with_ip_denial if {
    request := object.union(fixture, {"device": {"ip_verified": false}})
    result := decision with input as request with data.devices as registered_devices
    result.effect == "DENY"
    result.reason_code == "DEVICE_IP_NOT_ALLOWED"
}
