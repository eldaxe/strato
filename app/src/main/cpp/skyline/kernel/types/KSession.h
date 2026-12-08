// SPDX-License-Identifier: MPL-2.0
// Copyright © 2020 Skyline Team and Contributors (https://github.com/skyline-emu/)

#pragma once

#include "KSyncObject.h"

namespace skyline::service {
    class BaseService;
}

namespace skyline::kernel::type {
    /**
     * @brief KService holds a reference to a service, this is equivalent to KClientSession
     */
    class KSession : public KSyncObject {
      public:
        std::shared_ptr<service::BaseService> serviceObject;
        std::vector<std::shared_ptr<service::BaseService>> domains; //!< A vector of services that correspond to virtual handles
        std::vector<KHandle> freeDomainSlots; //!< Virtual handle slots freed by CloseDomainObject that can be recycled, so `domains` does not grow monotonically over a session
        KHandle handleIndex{}; //!< The currently allocated handle index
        bool isOpen{true}; //!< If the session is open or not
        bool isDomain{}; //!< If this is a domain session or not

        /**
         * @param serviceObject A shared pointer to the service class
         */
        KSession(const DeviceState &state, std::shared_ptr<service::BaseService> &serviceObject) : serviceObject(serviceObject), KSyncObject(state, KType::KSession) {}

        /**
         * @brief Adds a service to this domain session, recycling a freed virtual handle slot when possible
         * @return The virtual handle of the service in the domain
         */
        KHandle AddDomainObject(std::shared_ptr<service::BaseService> object) {
            if (!freeDomainSlots.empty()) {
                KHandle objectId{freeDomainSlots.back()};
                freeDomainSlots.pop_back();
                domains.at(objectId) = std::move(object);
                return objectId;
            }

            domains.push_back(std::move(object));
            return handleIndex++;
        }

        /**
         * @brief Closes a virtual handle in this domain session, freeing its slot for reuse by a later object
         */
        void CloseDomainObject(KHandle objectId) {
            auto &slot{domains.at(objectId)};
            if (slot) {
                slot.reset();
                freeDomainSlots.push_back(objectId);
            }
        }

        /**
         * @brief Converts this session into a domain session
         * @url https://switchbrew.org/wiki/IPC_Marshalling#Domains
         * @return The virtual handle of this service in the domain
         */
        KHandle ConvertDomain() {
            isDomain = true;
            return AddDomainObject(serviceObject);
        }
    };
}
