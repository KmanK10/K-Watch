import Charts
import SwiftUI

struct DiagnosticsView: View {
    @EnvironmentObject private var model: AppModel

    var body: some View {
        List {
            if let hello = model.hello {
                Section("Watch") {
                    row("Name", hello.name)
                    row("Device", hello.device)
                    row("Protocol", "\(hello.protocolVersion)")
                    if !hello.features.isEmpty {
                        row("Features", hello.features.joined(separator: ", "))
                    }
                }
            }
            if let diagnostics = model.diagnostics {
                Section("Firmware") {
                    row("Version", diagnostics.firmware)
                    row("Uptime", Format.uptime(diagnostics.uptime))
                    row("Restart", Format.restart(diagnostics.restartReason))
                    row("Watch time", Format.dayStamp(diagnostics.time))
                }
                Section("Memory") {
                    row("Heap free", Format.bytes(diagnostics.heapFree))
                    row("Heap minimum", Format.bytes(diagnostics.heapMin))
                    row("PSRAM free", Format.bytes(diagnostics.psramFree))
                }
                Section("Battery") {
                    row("Charge", diagnostics.battery.percent < 0 ? "Unknown" : "\(diagnostics.battery.percent)%")
                    row("Voltage", Format.voltage(diagnostics.battery.voltageMillivolts))
                    row("Charging", diagnostics.battery.charging ? "Yes" : "No")
                    row("USB", diagnostics.battery.usb ? "Yes" : "No")
                    row("History points", "\(diagnostics.batterySamples)")
                }
                Section {
                    row("Notifications", "\(diagnostics.notifications)")
                }
            } else {
                Section {
                    loadingRow(
                        model.link == .connected
                            ? "Reading diagnostics from the watch…"
                            : "Diagnostics appear when the watch is connected."
                    )
                }
            }
            batteryHistorySection
        }
        .listStyle(.insetGrouped)
        .scrollContentBackground(.hidden)
        .aboveTabBar()
        .background(Color.black)
        .refreshable { await model.refreshDiagnostics() }
    }

    @ViewBuilder
    private var batteryHistorySection: some View {
        Section("Battery history") {
            batteryChart
                .frame(height: 160)
                .frame(maxWidth: .infinity)
                .listRowInsets(EdgeInsets(top: 12, leading: 16, bottom: 12, trailing: 16))

            if let history = model.batteryHistory {
                // Wall-clock can jump when CTS syncs, so ring order is not always left-to-right.
                let samples = history.samples.sorted { $0.time < $1.time }
                if samples.isEmpty {
                    Text("No samples yet. The watch logs about every \(history.intervalSeconds / 60) minutes once a battery is present.")
                        .foregroundStyle(.secondary)
                } else if let first = samples.first, let last = samples.last {
                    row("Span", "\(Format.dayStamp(first.time)) → \(Format.dayStamp(last.time))")
                    row("Samples", "\(samples.count) · every \(history.intervalSeconds / 60) min")
                    let screen = samples.reduce(0) { $0 + $1.screenOnSeconds }
                    row("Screen on", Format.uptime(screen))
                    row("Latest", "\(last.percent)% · \(Format.voltage(last.voltageMillivolts))")
                }
            }
        }
    }

    private var batteryChart: some View {
        let samples = (model.batteryHistory?.samples ?? []).sorted { $0.time < $1.time }
        return ZStack {
            if samples.isEmpty {
                RoundedRectangle(cornerRadius: 8, style: .continuous)
                    .fill(Theme.card.opacity(0.55))
                if model.batteryHistoryLoading {
                    ProgressView("Loading history…")
                        .controlSize(.regular)
                } else {
                    Text(model.link == .connected
                         ? "No battery samples yet"
                         : "Connect the watch to load history")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                        .multilineTextAlignment(.center)
                        .padding(.horizontal, 12)
                }
            } else {
                Chart {
                    ForEach(voltageRuns(samples)) { run in
                        ForEach(run.samples) { sample in
                            if let millivolts = plottedMillivolts(sample) {
                                LineMark(
                                    x: .value("Time", Date(timeIntervalSince1970: TimeInterval(sample.time))),
                                    y: .value("mV", millivolts),
                                    // A numeric series id gets folded into the Y scale and draws 4 V as millions.
                                    series: .value("Run", "\(run.id)")
                                )
                                .interpolationMethod(.linear)
                                .foregroundStyle(run.charging ? Color.green : Color.orange)
                            }
                        }
                    }
                }
                .chartYScale(domain: millivoltDomain(samples))
                .chartYAxis {
                    AxisMarks(position: .trailing) { value in
                        AxisGridLine()
                        AxisValueLabel {
                            if let millivolts = value.as(Double.self) {
                                Text(String(format: "%.2f", millivolts / 1000))
                            }
                        }
                    }
                }
                .chartXAxis {
                    AxisMarks(values: .automatic(desiredCount: 3)) { _ in
                        AxisGridLine()
                        AxisValueLabel(format: .dateTime.hour().minute())
                    }
                }
                if model.batteryHistoryLoading {
                    ProgressView()
                        .padding(8)
                        .background(.ultraThinMaterial, in: Capsule())
                }
            }
        }
    }

    /// Li-ion voltages only. A stray reading would otherwise stretch the axis into scientific notation.
    private func plottedMillivolts(_ sample: BatterySample) -> Double? {
        let millivolts = Double(sample.voltageMillivolts)
        guard (2500 ... 5000).contains(millivolts) else { return nil }
        return millivolts
    }

    private func millivoltDomain(_ samples: [BatterySample]) -> ClosedRange<Double> {
        let values = samples.compactMap(plottedMillivolts)
        guard let lo = values.min(), let hi = values.max() else { return 3600 ... 4300 }
        let span = hi - lo
        let pad = span < 80 ? 40.0 : span * 0.15
        return (lo - pad) ... (hi + pad)
    }

    private struct VoltageRun: Identifiable {
        let id: Int
        let charging: Bool
        let samples: [BatterySample]
    }

    /// One stretch of the line. A segment is green when either sample was charging, so the
    /// line stays green for the whole charge instead of marking only the moment it started.
    private func voltageRuns(_ samples: [BatterySample]) -> [VoltageRun] {
        guard samples.count >= 2 else { return [] }
        func segmentCharging(_ index: Int) -> Bool {
            samples[index].charging || samples[index + 1].charging
        }
        var runs: [VoltageRun] = []
        var start = 0
        var charging = segmentCharging(0)
        for index in 1..<(samples.count - 1) {
            let next = segmentCharging(index)
            if next == charging { continue }
            runs.append(VoltageRun(id: start, charging: charging, samples: Array(samples[start...index])))
            start = index
            charging = next
        }
        runs.append(VoltageRun(id: start, charging: charging, samples: Array(samples[start...])))
        return runs
    }

    private func loadingRow(_ message: String) -> some View {
        HStack(spacing: 10) {
            if model.link == .connected {
                ProgressView()
            }
            Text(message)
                .foregroundStyle(.secondary)
        }
    }

    private func row(_ title: String, _ value: String) -> some View {
        LabeledContent(title) {
            Text(value)
                .foregroundStyle(.secondary)
                .multilineTextAlignment(.trailing)
        }
    }
}
