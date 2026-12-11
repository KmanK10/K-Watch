import SwiftUI

struct RootView: View {
    private enum Tab: Hashable {
        case weather, watch, health, diagnostics
    }

    @EnvironmentObject private var model: AppModel
    /// Kept outside TabView so filling in watch data does not bounce back to Weather.
    @State private var tab: Tab = .weather

    var body: some View {
        VStack(spacing: 0) {
            ConnectionHeader()
            TabView(selection: $tab) {
                WeatherView()
                    .tabItem { Label("Weather", systemImage: "cloud.sun.fill") }
                    .tag(Tab.weather)
                SettingsView()
                    .tabItem { Label("Watch", systemImage: "applewatch") }
                    .tag(Tab.watch)
                HealthView()
                    .tabItem { Label("Health", systemImage: "figure.walk") }
                    .tag(Tab.health)
                DiagnosticsView()
                    .tabItem { Label("Diagnostics", systemImage: "waveform.path.ecg") }
                    .tag(Tab.diagnostics)
            }
        }
        .background(Color.black)
        .sheet(isPresented: $model.showLog) {
            NavigationStack {
                DebugLogView()
                    .navigationTitle("Debug log")
                    .navigationBarTitleDisplayMode(.inline)
                    .toolbar {
                        ToolbarItem(placement: .cancellationAction) {
                            Button("Clear", action: model.clearLog)
                        }
                        ToolbarItem(placement: .confirmationAction) {
                            Button("Done") { model.showLog = false }
                        }
                    }
            }
            .presentationDragIndicator(.visible)
        }
    }
}
