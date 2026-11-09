#pragma once

#include <string>

#include "condor/events.h"

namespace condor {

// Gateway interface from interface.md section 6. The engine only talks to
// brokers through this interface, so the rest of the engine can't tell
// whether a MockGateway or an IbkrGateway is running.
//
// Rules for implementers:
// - Callbacks may run on the gateway's own thread. A callback must only
//   convert the data into an event and push it onto the engine queue.
//   No engine logic inside callbacks.
// - submit() returns immediately. The result arrives later as
//   on_order_ack, on_fill, or on_order_reject.
// - After on_disconnect, the gateway tries to reconnect. The engine blocks
//   new orders while disconnected.

struct GatewayListener {
    virtual void on_tick(const TickEvent&) = 0;
    virtual void on_chain(const ChainEvent&) = 0;
    virtual void on_order_ack(const OrderAckEvent&) = 0;
    virtual void on_fill(const FillEvent&) = 0;
    virtual void on_order_reject(const OrderRejectEvent&) = 0;
    virtual void on_cancel_ack(const CancelAckEvent&) = 0;
    virtual void on_disconnect(const std::string& reason) = 0;
    virtual ~GatewayListener() = default;
};

class Gateway {
public:
    virtual bool connect() = 0;
    virtual void disconnect() = 0;
    virtual void subscribe(const std::string& underlying) = 0;
    virtual void submit(const Order& order) = 0;
    virtual void cancel(const std::string& order_id) = 0;
    virtual void set_listener(GatewayListener* listener) = 0;
    virtual ~Gateway() = default;
};

}  // namespace condor
