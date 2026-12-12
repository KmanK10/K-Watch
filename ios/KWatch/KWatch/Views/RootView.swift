import SwiftUI

struct RootView: View {
    @EnvironmentObject private var model: AppModel
    /// Kept outside TabView so filling in watch data does not bounce back to Weather.
    @State private var tab: AppModel.WatchPage = .weather

    var body: some View {
        VStack(spacing: 0) {
            ConnectionHeader()
            TabView(selection: $tab) {
                WeatherView()
                    .tabItem { Label("Weather", systemImage: "cloud.sun.fill") }
                    .tag(AppModel.WatchPage.weather)
                SettingsView()
                    .tabItem { Label("Watch", systemImage: "applewatch") }
                    .tag(AppModel.WatchPage.watch)
                HealthView()
                    .tabItem { Label("Health", systemImage: "figure.walk") }
                    .tag(AppModel.WatchPage.health)
                DiagnosticsView()
                    .tabItem { Label("Diagnostics", systemImage: "waveform.path.ecg") }
                    .tag(AppModel.WatchPage.diagnostics)
            }
        }
        .background(Color.black)
        .onAppear { model.pageShown(tab) }
        .onChange(of: tab) { _, newTab in model.pageShown(newTab) }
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
