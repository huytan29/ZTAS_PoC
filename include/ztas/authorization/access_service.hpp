#pragma once

#include "ztas/authorization/access_types.hpp"

class AuditLogger;
class PolicyClient;
class SecureDataStore;

class AccessService {
public:
    AccessService(
        const PolicyClient& policy_client,
        const AuditLogger& audit_logger,
        const SecureDataStore& data_store
    );

    AccessDecision authorize(
        const AccessRequest& request
    ) const;

private:
    const PolicyClient& policy_client_;
    const AuditLogger& audit_logger_;
    const SecureDataStore& data_store_;
};
