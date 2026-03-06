// 1. FIX: Define NOMINMAX to prevent Windows macros from breaking std::min/std::max
#define NOMINMAX 

#include "EWrapper.h"
#include "EClientSocket.h"
#include "EReaderOSSignal.h"
#include "EReader.h"
#include "Contract.h"
#include "Order.h"
#include "DefaultEWrapper.h"
#include <iostream>
#include <vector>
#include <thread>
#include <chrono>
#include <deque>
#include <fstream>
#include <map>
#include <algorithm>
#include <iomanip>
#include <sstream>
#include <cmath>
#include <mutex>

// Configuration per instructions
const double STARTING_CASH = 3000.0;
const std::vector<double> V_LIMITS = { 0.1, 0.15, 0.35, 0.55, 0.75, 0.95, 1.15, 1.45, 1.85, 2.15 };

// 2. FIX: Updated Wiggle Struct with Constructors
struct Wiggle {
    double tv1, pv1, tv2, v_val;
    std::chrono::system_clock::time_point start_time, end_time;

    // Default Constructor (Required for "Wiggle max_wiggle;" declaration)
    Wiggle() : tv1(0), pv1(0), tv2(0), v_val(0) {}

    // Parameterized Constructor (Matches your call in processTick)
    Wiggle(double t1, double p1, double t2, double v,
        std::chrono::system_clock::time_point s,
        std::chrono::system_clock::time_point e)
        : tv1(t1), pv1(p1), tv2(t2), v_val(v), start_time(s), end_time(e) {
    }
};

// Logger Utility
class Logger {
    std::mutex mtx;
    std::ofstream logFile;
public:
    Logger(const std::string& filename) { logFile.open(filename, std::ios::app); }
    void log(const std::string& msg) {
        std::lock_guard<std::mutex> lock(mtx);
        std::cout << msg << std::endl;
        if (logFile.is_open()) logFile << msg << std::endl;
    }
};
Logger logger("trading_log.txt");

// --- PVAR Engine ---
class PVAR_Engine {
public:
    std::deque<double> peaks;
    std::deque<std::pair<std::chrono::system_clock::time_point, double>> pva_history;
    double current_pva = 0.0;
    double current_pvar = 0.0;
    double trend_ref = 0.0;
    bool trend_up = true;

    void processTick(double price, std::chrono::system_clock::time_point current_time) {
        if (trend_ref == 0) { trend_ref = price; return; }
        if (trend_up) {
            if (price > trend_ref) trend_ref = price;
            else if (price < trend_ref - 0.1) {
                peaks.push_back(trend_ref);
                if (peaks.size() > 500) peaks.pop_front();
                calculatePVA();
                trend_up = false; trend_ref = price;
            }
        }
        else {
            if (price < trend_ref) trend_ref = price;
            else if (price > trend_ref + 0.1) {
                trend_up = true; trend_ref = price;
            }
        }
        updatePVAR(current_time);
    }

private:
    void calculatePVA() {
        double sum = 0;
        for (double p : peaks) sum += p;
        current_pva = peaks.empty() ? 0 : sum / peaks.size();
    }

    void updatePVAR(std::chrono::system_clock::time_point current_time) {
        pva_history.push_back({ current_time, current_pva });
        while (!pva_history.empty() && std::chrono::duration_cast<std::chrono::seconds>(current_time - pva_history.front().first).count() > 5) {
            pva_history.pop_front();
        }
        if (pva_history.size() > 1) {
            double time_diff = std::chrono::duration_cast<std::chrono::duration<double>>(current_time - pva_history.front().first).count();
            current_pvar = (current_pva - pva_history.front().second) / (time_diff > 0 ? time_diff : 1.0);
        }
    }
};

// --- MEVW Engine ---
class MEVW_Engine {
public:
    double TV1 = 0.0, PV1 = 0.0;
    bool has_base = false;
    std::chrono::system_clock::time_point tv1_time;
    std::deque<Wiggle> wiggles;

    // FIX: Initialized using default constructor (zeroes)
    Wiggle max_wiggle;

    bool has_max_wiggle = false;
    double final_v = 0.0;

    double getLargestVN(double diff) {
        double found = 0.0;
        for (double v : V_LIMITS) if (diff >= v) found = v; else break;
        return found;
    }

    void processTick(double price, std::chrono::system_clock::time_point current_time) {
        if (TV1 == 0) { TV1 = price; tv1_time = current_time; return; }

        if (!has_base) {
            double ref_tv1 = wiggles.empty() ? TV1 : wiggles.back().tv2;

            if (!wiggles.empty() && price < wiggles.back().tv2) {
                Wiggle& last = wiggles.back();
                last.tv2 = price;
                last.end_time = current_time;

                // FIX: Used (std::min) to protect against Windows macro issues
                last.v_val = getLargestVN((std::min)(last.pv1 - last.tv1, last.pv1 - last.tv2));

                if (has_max_wiggle && last.pv1 >= max_wiggle.pv1) max_wiggle = last;
                return;
            }

            double diff_up = price - ref_tv1;
            if (getLargestVN(diff_up) >= 0.1) {
                if (has_max_wiggle && price > max_wiggle.pv1) {
                    TV1 = max_wiggle.tv1;
                    tv1_time = max_wiggle.start_time;
                    PV1 = price;
                    has_max_wiggle = false;
                }
                else {
                    TV1 = ref_tv1;
                    tv1_time = current_time;
                    PV1 = price;
                }
                has_base = true;
            }
        }
        else {
            if (price > PV1) {
                if (has_max_wiggle && price > max_wiggle.pv1) {
                    TV1 = max_wiggle.tv1; tv1_time = max_wiggle.start_time;
                    has_max_wiggle = false;
                }
                PV1 = price;
            }
            else {
                double drop = PV1 - price;
                if (getLargestVN(drop) >= 0.1) {
                    // FIX: This line now works because Wiggle has a matching constructor
                    Wiggle w(TV1, PV1, price, getLargestVN((std::min)(PV1 - TV1, drop)), tv1_time, current_time);

                    if (!has_max_wiggle || w.pv1 > max_wiggle.pv1) {
                        max_wiggle = w; has_max_wiggle = true;
                    }
                    wiggles.push_back(w);
                    has_base = false;
                }
            }
        }
    }

    void calculateMEVW() {
        std::map<double, double> weights;
        for (const auto& w : wiggles) weights[w.v_val] += w.v_val;
        if (weights.empty()) { final_v = 0.0; return; }

        std::vector<std::pair<double, double>> sorted;

        // FIX: Replaced structured binding [v, weight] with standard loop to fix "undefined identifier" errors
        for (auto const& item : weights) {
            sorted.push_back({ item.first, item.second });
        }

        std::sort(sorted.begin(), sorted.end(), [](auto& a, auto& b) { return a.second > b.second; });

        if (sorted.size() >= 3 && sorted[1].second >= 0.9 * sorted[0].second && sorted[2].second >= 0.9 * sorted[0].second) {
            final_v = (std::max)({ sorted[0].first, sorted[1].first, sorted[2].first });
        }
        else {
            final_v = sorted[0].first;
        }
    }

    void manageWindow(std::chrono::system_clock::time_point now, bool tradable) {
        auto duration = tradable ? std::chrono::minutes(10) : std::chrono::hours(4);
        while (!wiggles.empty() && (now - wiggles.front().end_time) > duration) wiggles.pop_front();
    }
};

// --- IBKR Bot Logic ---
class VolatilityBot : public DefaultEWrapper {
public:
    EClientSocket* m_client;
    EReaderOSSignal m_signal;
    PVAR_Engine pvar;
    MEVW_Engine mevw;
    double m_cash = STARTING_CASH;
    int m_pos = 0;
    std::chrono::system_clock::time_point m_startTime;
    std::chrono::system_clock::time_point m_lastTradeTime;

    VolatilityBot() : m_signal() { m_client = new EClientSocket(this, &m_signal); }

    void tickByTickAllLast(int reqId, int tickType, time_t time, double price, Decimal size, const TickAttribLast& attribs, const std::string& exchange, const std::string& specCond) override {
        // ADD THIS: Visual Heartbeat
        std::cout << "[DATA] Price: " << price << " | Size: " << (long long)size << " | Wiggles: " << mevw.wiggles.size() << std::endl;

        auto now = std::chrono::system_clock::from_time_t(time);
        if (m_startTime == std::chrono::system_clock::time_point()) {
            m_startTime = now;
            std::cout << ">>> Warm-up started at " << time << " <<<" << std::endl;
        }

        mevw.processTick(price, now);
        pvar.processTick(price, now);

        bool tradable = (mevw.final_v >= 0.2 && mevw.wiggles.size() >= 3);
        mevw.manageWindow(now, tradable);

        if (std::chrono::duration_cast<std::chrono::minutes>(now - m_startTime).count() >= 2) {
            mevw.calculateMEVW();
            executeTradeLogic(price, now, tradable);
        }
    }

    void executeTradeLogic(double price, std::chrono::system_clock::time_point now, bool tradable) {
        if (std::chrono::duration_cast<std::chrono::seconds>(now - m_lastTradeTime).count() < 5 && m_pos == 0) return;

        double V = mevw.final_v;
        double PVA = pvar.current_pva;
        double PVAR = pvar.current_pvar;

        double buyTarget = PVA + (PVAR * 0.5) - (0.8 * V);
        double sellTarget = PVA + (PVAR * 0.5) - (0.2 * V);

        // FIX: Protected min macro
        double tolerance = (std::min)(0.1 * V, 0.005 * price) / price;

        if (tradable && V >= 0.2) {
            if (m_pos == 0) {
                if (price <= buyTarget * (1 + tolerance)) placeOrder("BUY", price, now);
                else if (price >= sellTarget * (1 - tolerance)) placeOrder("SELL", price, now);
            }
            else if (m_pos > 0 && price >= sellTarget) {
                placeOrder("SELL", price, now);
                placeOrder("SELL", price, now);
            }
        }
        else if (std::abs(PVAR) > 0.03 && m_pos == 0) {
            if (PVAR > 0.03) placeOrder("BUY", price, now);
            else placeOrder("SELL", price, now);
        }
    }

    void placeOrder(std::string action, double price, std::chrono::system_clock::time_point now) {
        int qty = (int)(m_cash / price);
        if (qty <= 0) return;

        m_lastTradeTime = now;
        if (action == "BUY") { m_pos += qty; m_cash -= qty * price; }
        else { m_pos -= qty; m_cash += qty * price; }

        std::stringstream ss;
        ss << std::fixed << std::setprecision(3)
            << "Time=" << std::chrono::system_clock::to_time_t(now)
            << ", Order=" << action << " " << qty << " @ " << price
            << ", Cash=" << m_cash << ", Pos=" << m_pos
            << ", Wiggles=" << mevw.wiggles.size() << ", V=" << mevw.final_v;
        logger.log(ss.str());
    }

    // EWrapper Implementations
    void error(int id, int errorCode, const std::string& errorString, const std::string& advancedOrderRejectJson) override {
        // Print to std::cout so you don't miss it in the debug console
        std::cout << "!!! TWS MESSAGE [" << errorCode << "]: " << errorString << std::endl;
    }
    void connectionClosed() override { std::cout << "Connection Closed." << std::endl; }
    void connectAck() override { std::cout << "TWS API Connected." << std::endl; }
    void tickPrice(TickerId tickerId, TickType field, double price, const TickAttrib& attrib) override {}
    void tickSize(TickerId tickerId, TickType field, Decimal size) override {}
    void tickOptionComputation(TickerId tickerId, TickType tickType, int tickAttrib, double impliedVol, double delta, double optPrice, double pvDividend, double gamma, double vega, double theta, double undPrice) override {}
    void tickGeneric(TickerId tickerId, TickType tickType, double value) override {}
    void tickString(TickerId tickerId, TickType tickType, const std::string& value) override {}
    void tickEFP(TickerId tickerId, TickType tickType, double basisPoints, const std::string& formattedBasisPoints, double totalDividends, int holdDays, const std::string& futureLastTradeDate, double dividendImpact, double dividendsToLastTradeDate) override {}
    void orderStatus(OrderId orderId, const std::string& status, Decimal filled, Decimal remaining, double avgFillPrice, int permId, int parentId, double lastFillPrice, int clientId, const std::string& whyHeld, double mktCapPrice) override {}
    void openOrder(OrderId orderId, const Contract& contract, const Order& order, const OrderState& orderState) override {}
    void openOrderEnd() override {}
    void winError(const std::string& str, int lastError) override {}
    void updateAccountValue(const std::string& key, const std::string& val, const std::string& currency, const std::string& accountName) override {}
    void updatePortfolio(const Contract& contract, Decimal position, double marketPrice, double marketValue, double averageCost, double unrealizedPNL, double realizedPNL, const std::string& accountName) override {}
    void updateAccountTime(const std::string& timeStamp) override {}
    void accountDownloadEnd(const std::string& accountName) override {}
    void nextValidId(OrderId orderId) override { std::cout << "Next Valid Id: " << orderId << std::endl; }
    void contractDetails(int reqId, const ContractDetails& contractDetails) override {}
    void bondContractDetails(int reqId, const ContractDetails& contractDetails) override {}
    void contractDetailsEnd(int reqId) override {}
    void execDetails(int reqId, const Contract& contract, const Execution& execution) override {}
    void execDetailsEnd(int reqId) override {}
    void updateMktDepth(TickerId id, int position, int operation, int side, double price, Decimal size) override {}
    void updateMktDepthL2(TickerId id, int position, const std::string& marketMaker, int operation, int side, double price, Decimal size, bool isSmartDepth) override {}
    void updateNewsBulletin(int msgId, int msgType, const std::string& newsMessage, const std::string& originExch) override {}
    void managedAccounts(const std::string& accountsList) override {}
    void receiveFA(faDataType pFaDataType, const std::string& cxml) override {}
    void historicalData(TickerId reqId, const Bar& bar) override {}
    void historicalDataEnd(int reqId, const std::string& startDateStr, const std::string& endDateStr) override {}
    void scannerParameters(const std::string& xml) override {}
    void scannerData(int reqId, int rank, const ContractDetails& contractDetails, const std::string& distance, const std::string& benchmark, const std::string& projection, const std::string& legsStr) override {}
    void scannerDataEnd(int reqId) override {}
    void realtimeBar(TickerId reqId, long time, double open, double high, double low, double close, Decimal volume, Decimal wap, int count) override {}
    void currentTime(long time) override {}
    void fundamentalData(TickerId reqId, const std::string& data) override {}
    void deltaNeutralValidation(int reqId, const DeltaNeutralContract& deltaNeutralContract) override {}
    void tickSnapshotEnd(int reqId) override {}
    void marketDataType(TickerId reqId, int marketDataType) override {}
    void commissionReport(const CommissionReport& commissionReport) override {}
    void position(const std::string& account, const Contract& contract, Decimal position, double avgCost) override {}
    void positionEnd() override {}
    void accountSummary(int reqId, const std::string& account, const std::string& tag, const std::string& value, const std::string& curency) override {}
    void accountSummaryEnd(int reqId) override {}
    void verifyMessageAPI(const std::string& apiData) override {}
    void verifyCompleted(bool isSuccessful, const std::string& errorText) override {}
    void displayGroupList(int reqId, const std::string& groups) override {}
    void displayGroupUpdated(int reqId, const std::string& contractInfo) override {}
    void verifyAndAuthMessageAPI(const std::string& apiData, const std::string& xyzChallenge) override {}
    void verifyAndAuthCompleted(bool isSuccessful, const std::string& errorText) override {}
    void positionMulti(int reqId, const std::string& account, const std::string& modelCode, const Contract& contract, Decimal pos, double avgCost) override {}
    void positionMultiEnd(int reqId) override {}
    void accountUpdateMulti(int reqId, const std::string& account, const std::string& modelCode, const std::string& key, const std::string& value, const std::string& currency) override {}
    void accountUpdateMultiEnd(int reqId) override {}
    void securityDefinitionOptionalParameter(int reqId, const std::string& exchange, int underlyingConId, const std::string& tradingClass, const std::string& multiplier, const std::set<std::string>& expirations, const std::set<double>& strikes) override {}
    void securityDefinitionOptionalParameterEnd(int reqId) override {}
    void softDollarTiers(int reqId, const std::vector<SoftDollarTier>& tiers) override {}
    void familyCodes(const std::vector<FamilyCode>& familyCodes) override {}
    void symbolSamples(int reqId, const std::vector<ContractDescription>& contractDescriptions) override {}
    void mktDepthExchanges(const std::vector<DepthMktDataDescription>& depthMktDataDescriptions) override {}
    void tickNews(int tickerId, time_t timeStamp, const std::string& providerCode, const std::string& articleId, const std::string& headline, const std::string& extraData) override {}
    void smartComponents(int reqId, const SmartComponentsMap& theMap) override {}
    void tickReqParams(int tickerId, double minTick, const std::string& bboExchange, int snapshotPermissions) override {}
    void newsProviders(const std::vector<NewsProvider>& newsProviders) override {}
    void newsArticle(int requestId, int articleType, const std::string& articleText) override {}
    void historicalNews(int requestId, const std::string& time, const std::string& providerCode, const std::string& articleId, const std::string& headline) override {}
    void historicalNewsEnd(int requestId, bool hasMore) override {}
    void headTimestamp(int reqId, const std::string& headTimestamp) override {}
    void histogramData(int reqId, const HistogramDataVector& data) override {}
    void historicalDataUpdate(TickerId reqId, const Bar& bar) override {}
    void rerouteMktDataReq(int reqId, int conid, const std::string& exchange) override {}
    void rerouteMktDepthReq(int reqId, int conid, const std::string& exchange) override {}
    void marketRule(int marketRuleId, const std::vector<PriceIncrement>& priceIncrements) override {}
    void pnl(int reqId, double dailyPnL, double unrealizedPnL, double realizedPnL) override {}
    void pnlSingle(int reqId, Decimal pos, double dailyPnL, double unrealizedPnL, double realizedPnL, double value) override {}
    void historicalTicks(int reqId, const std::vector<HistoricalTick>& ticks, bool done) override {}
    void historicalTicksBidAsk(int reqId, const std::vector<HistoricalTickBidAsk>& ticks, bool done) override {}
    void historicalTicksLast(int reqId, const std::vector<HistoricalTickLast>& ticks, bool done) override {}
    void tickByTickBidAsk(int reqId, time_t time, double bidPrice, double askPrice, Decimal bidSize, Decimal askSize, const TickAttribBidAsk& tickAttribBidAsk) override {}
    void tickByTickMidPoint(int reqId, time_t time, double midPoint) override {}
    void orderBound(long long orderId, int apiClientId, int apiOrderId) override {}
    void completedOrder(const Contract& contract, const Order& order, const OrderState& orderState) override {}
    void completedOrdersEnd() override {}
    void replaceFAEnd(int reqId, const std::string& text) override {}
    void wshMetaData(int reqId, const std::string& dataJson) override {}
    void wshEventData(int reqId, const std::string& dataJson) override {}
    void historicalSchedule(int reqId, const std::string& startDateTime, const std::string& endDateTime, const std::string& timeZone, const std::vector<HistoricalSession>& sessions) override {}
    void userInfo(int reqId, const std::string& whiteBrandingId) override {}
};

int main() {
    VolatilityBot bot;
    bot.m_client->eConnect("127.0.0.1", 7497, 0);

    if (bot.m_client->isConnected()) {
        std::cout << "Connected to TWS" << std::endl;

        std::thread readerThread([&bot]() {
            EReader reader(bot.m_client, &bot.m_signal);
            reader.start();
            while (bot.m_client->isConnected()) {
                bot.m_signal.waitForSignal();
                reader.processMsgs();
            }
            });
        readerThread.detach();

        Contract contract;
        contract.symbol = "TSLA";
        contract.secType = "STK";
        contract.currency = "USD";
        contract.exchange = "SMART";

        bot.m_client->reqTickByTickData(1001, contract, "AllLast", 0, false);

        while (true) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    }
    return 0;
} // 6. FIX: Removed extra '}' that was here