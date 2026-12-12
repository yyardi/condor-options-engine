#pragma once

#include <memory>
#include <string>

#include "condor/gateway.h"

namespace condor {

// Connection and chain-discovery settings for the IBKR gateway.
struct IbkrConfig {
    std::string host = "127.0.0.1";
    int port = 7497;      // TWS paper trading; IB Gateway paper is 4002
    int client_id = 7;    // any id not used by another API client
    // Which expiry to publish: the one closest to this many days out.
    // 0 means the nearest expiry.
    int target_dte = 0;
    // Chain width: this many strikes each side of spot.
    int strikes_each_side = 10;
    // Keep only strikes that are a multiple of this many dollars. 0 keeps all.
    int strike_step = 0;
    // How often a CHAIN snapshot is assembled and emitted.
    int snapshot_interval_ms = 5000;
    // How long any single TWS request may take before the pipeline gives up.
    int request_timeout_ms = 15000;
    // 1 live, 2 frozen, 3 delayed, 4 delayed-frozen. 4 gives live data when the
    // account pays for it, otherwise 15-minute delayed, and the last quotes
    // when the market is closed.
    int market_data_type = 4;
};

// Gateway over the IB TWS API (paper or live, decided by what the configured
// port connects to). Built only with -DCONDOR_WITH_IBKR=ON; see
// scripts/fetch_tws_api.sh and engine/README-ibkr.md.
//
// v1 scope: connect, streaming underlying ticks, CHAIN snapshots of the
// front expiry around spot, and multi-leg LIMIT orders as SMART BAG combos
// (conids come from chain discovery, so subscribe() must have run before
// submit() can map legs). Callbacks arrive on the gateway's reader thread
// and only convert data and notify the listener, per interface.md section 6.
class IbkrGateway : public Gateway {
public:
    explicit IbkrGateway(IbkrConfig config);
    ~IbkrGateway() override;
    IbkrGateway(const IbkrGateway&) = delete;
    IbkrGateway& operator=(const IbkrGateway&) = delete;

    // Connects to TWS/IB Gateway and starts the message thread. False if
    // nothing accepts the connection.
    bool connect() override;
    void disconnect() override;
    // Starts the market data pipeline for one underlying: resolve the
    // contract, stream ticks, pick the front expiry, then emit a CHAIN
    // snapshot every snapshot_interval_ms.
    void subscribe(const std::string& underlying) override;
    // Places the legs as one SMART BAG combo LIMIT order. Rejects via
    // on_order_reject when disconnected or when a leg's conid is unknown.
    void submit(const Order& order) override;
    void cancel(const std::string& order_id) override;
    void set_listener(GatewayListener* listener) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace condor
