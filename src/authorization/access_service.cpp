#include "ztas/authorization/access_service.hpp"

#include "ztas/audit/audit_logger.hpp"
#include "ztas/policy/policy_client.hpp"
#include "ztas/data/secure_data_store.hpp"

AccessService::AccessService(
    const PolicyClient& policy_client,
    const AuditLogger& audit_logger,
    const SecureDataStore& data_store
) : policy_client_(policy_client),
    audit_logger_(audit_logger), data_store_(data_store) {}

AccessDecision AccessService::authorize(
    const AccessRequest& request
) const {
    const auto policy_decision =
        policy_client_.decide(request);

    if (!policy_decision.has_value()) {
        audit_logger_.write({
            {"event_type", "AUTHZ_ERROR"},
            {"username", request.subject.username},
            {"role", request.subject.role},
            {"auth_level", request.subject.auth_level},
            {"account_expires_at", request.subject.account_expires_at},
            {"device_id", request.device_id},
            {"device_key_verified", request.device_key_verified},
            {"source_ip", request.source_ip},
            {"source_ip_verified", request.source_ip_verified},
            {"location_id", request.location_id},
            {"resource_id", request.resource.id},
            {"resource_level", request.resource.level},
            {"decision_scope", request.resource.zone_access ? "zone" : "resource"},
            {"action", request.action},
            {"rule_id", "ZTAS-9001"},
            {"reason_code", "OPA_UNAVAILABLE"},
            {"severity", "critical"}
        });

        return {
            false,
            "DENY",
            "ZTAS-9001",
            "OPA_UNAVAILABLE",
            "critical",
            "unavailable",
            request.subject.auth_level,
            request.subject.auth_level,
            request.resource.id
        };
    }

    AccessDecision decision = *policy_decision;
    decision.resource_id = request.resource.id;

    if ((decision.effect == "PERMIT" || decision.effect == "STEP_UP") && data_store_.trust_review_pending(
            request.subject.username, request.device_id, request.resource.id)) {
        decision.effect = "DENY";
        decision.rule_id = "ZTAS-1010";
        decision.reason_code = "DEVICE_TRUST_REVIEW_PENDING";
        decision.severity = "high";
    }

    if (decision.effect == "DENY" && decision.reason_code == "DEVICE_TRUST_INSUFFICIENT" &&
        data_store_.enqueue_trust_review(request.subject.username, request.device_id,
            request.resource.id, request.location_id, request.source_ip)) {
        audit_logger_.write({{"event_type", "DEVICE_TRUST_REVIEW_REQUESTED"},
            {"username", request.subject.username}, {"device_id", request.device_id},
            {"resource_id", request.resource.id}, {"source_ip", request.source_ip},
            {"reason_code", "DEVICE_TRUST_INSUFFICIENT"}, {"severity", "high"}});
    }

    audit_logger_.write({
        {"event_type", "AUTHZ_DECISION"},
        {"username", request.subject.username},
        {"role", request.subject.role},
        {"auth_level", request.subject.auth_level},
        {"account_expires_at", request.subject.account_expires_at},
        {"device_id", request.device_id},
        {"device_key_verified", request.device_key_verified},
        {"source_ip", request.source_ip},
        {"source_ip_verified", request.source_ip_verified},
        {"location_id", request.location_id},
        {"resource_id", request.resource.id},
        {"resource_level", request.resource.level},
        {"decision_scope", request.resource.zone_access ? "zone" : "resource"},
        {"action", request.action},
        {"effect", decision.effect},
        {"rule_id", decision.rule_id},
        {"reason_code", decision.reason_code},
        {"severity", decision.severity},
        {"current_auth_level", decision.current_auth_level},
        {"required_auth_level", decision.required_auth_level},
        {"policy_version", decision.policy_version}
    });

    return decision;
}
