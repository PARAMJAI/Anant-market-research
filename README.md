# Ananta Quantitative Research: Market Microstructure Analysis

This repository is dedicated to the study of high-frequency trading (HFT) patterns and market microstructure, specifically focusing on **TSLA (Tesla, Inc.)** equities.

## 🚀 Research Objective
The primary goal is to analyze nanosecond-resolution tick-by-tick data to identify liquidity imbalances and order-flow toxicity. Using institutional-grade datasets (PCAP/CSV), we aim to model "All Last" trade logs to detect cross-session price discovery patterns.

## 🧠 Why 1M Token Context is Required
Quantitative analysis of "All Last" trade data involves processing tens of thousands of individual events per session. 
- **Sequence Continuity:** To identify predictive patterns, we must maintain the entire day's sequence in a single context window.
- **Microstructure Memory:** Small context windows (128k/200k) force truncation, which destroys the temporal relationship between morning volatility and afternoon liquidity shifts.
- **Large-Scale Ingestion:** A single 24-hour log of TSLA tick data often exceeds 600,000 tokens when formatted for LLM reasoning.

## 🛠 Tech Stack
- **Language:** Python 3.11+
- **APIs:** Interactive Brokers (IBKR TWS API), Databento, Google Vertex AI (Claude 4.6)
- **Data Formats:** PCAP, CSV (Tick-by-Tick)
- **Math:** Time-series analysis, Shannon entropy in trade sequences, and stochastic modeling.

## 📉 Status
Currently configuring the **Claude Opus 4.6 (Enterprise Edition)** pipeline via Vertex AI to stress-test 1M token ingestion of historical TSLA trade logs.
