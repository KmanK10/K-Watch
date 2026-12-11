import Charts
import SwiftUI

struct DiagnosticsView: View {
    @EnvironmentObject private var model: AppModel

    var body: some View {
        Group {
            if let diagnostics = model.diagnostics {
                report(diagnostics)
            } else {
                ContentUnavailableView {
                    Label("No diagnostics yet", systemImage: "waveform.path.ecg")
                } description: {
                    Text(model.link == .connected
                         ? "Reading diagnostics from the watch."
                         : "Diagnostics appear when the watch is connected.")
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity)
            }
        }
        .background(Color.black)
        .onAppear { Task { await model.refreshDiagnostics() } }
        .refreshable { await model.refreshDiagnostics() }
    }

    private func report(_ diagnostics: Diagnostics) -> some View {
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
            if let history = model.batteryHistory {
                batteryHistorySection(history)
            }
            Section {
                row("Notifications", "\(diagnostics.notifications)")
            }
        }
        .listStyle(.insetGrouped)
        .scrollContentBackground(.hidden)
        .aboveTabBar()
    }

    @ViewBuilder
    private func batteryHistorySection(_ history: BatteryHistory) -> some View {
        // Wall-clock can jump when CTS syncs, so ring order is not always left-to-right on the chart.
        let samples = history.samples.sorted { $0.time < $1.time }
        Section("Battery history") {
            if samples.isEmpty {
                Text("No samples yet. The watch logs about every \(history.intervalSeconds / 60) minutes once a battery is present.")
                    .foregroundStyle(.secondary)
            } else {
                Chart {
                    ForEach(Array(samples.enumerated()), id: \.offset) { _, sample in
                        LineMark(
                            x: .value("Time", Date(timeIntervalSince1970: TimeInterval(sample.time))),
                            y: .value("mV", sample.voltageMillivolts)
                        )
                        .interpolationMethod(.linear)
                        .foregroundStyle(.orange)
                        if sample.charging {
                            PointMark(
                                x: .value("Time", Date(timeIntervalSince1970: TimeInterval(sample.time))),
                                y: .value("mV", sample.voltageMillivolts)
                            )
                            .foregroundStyle(.green)
                        }
                    }
                }
                .chartYScale(domain: .automatic(includesZero: false))
                .chartXAxis {
                    AxisMarks(values: .automatic(desiredCount: 3)) { _ in
                        AxisGridLine()
                        AxisValueLabel(format: .dateTime.hour().minute())
                    }
                }
                .frame(height: 160)
                .listRowInsets(EdgeInsets(top: 12, leading: 16, bottom: 12, trailing: 16))

                if let first = samples.first, let last = samples.last {
                    row("Span", "\(Format.dayStamp(first.time)) → \(Format.dayStamp(last.time))")
                    row("Samples", "\(samples.count) · every \(history.intervalSeconds / 60) min")
                    let screen = samples.reduce(0) { $0 + $1.screenOnSeconds }
                    row("Screen on", Format.uptime(screen))
                    row("Latest", "\(last.percent)% · \(Format.voltage(last.voltageMillivolts))")
                }
            }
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
