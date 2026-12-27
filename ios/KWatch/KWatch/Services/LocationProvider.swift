import CoreLocation
import Foundation
import MapKit
import UIKit

/// When-in-use location, plus significant-change updates while the app is running.
/// A free Apple ID can use When In Use. Background relaunch for location would also need
/// Always authorization, so a weather request while the app is suspended uses the last fix.
@MainActor
final class LocationProvider: NSObject, ObservableObject {
    @Published private(set) var coordinate: GeoPoint?
    @Published private(set) var placeName: String?
    @Published private(set) var access: LocationAccess = .notDetermined

    var onLocation: (@MainActor (GeoPoint) -> Void)?
    var onAccess: (@MainActor (LocationAccess) -> Void)?

    private let manager = CLLocationManager()
    private var lastDelivered: CLLocation?
    /// When iOS last reported a position. Nil until the first one since launch.
    private var lastFix: Date?
    /// Where `placeName` was looked up, so a move can be told from the saved name.
    private var placePoint: GeoPoint?
    private static let latitudeKey = "location.lat"
    private static let longitudeKey = "location.lon"
    private static let placeKey = "location.place"
    private static let placeLatitudeKey = "location.place.lat"
    private static let placeLongitudeKey = "location.place.lon"

    override init() {
        super.init()
        if UserDefaults.standard.object(forKey: Self.latitudeKey) != nil {
            let point = GeoPoint(
                latitude: UserDefaults.standard.double(forKey: Self.latitudeKey),
                longitude: UserDefaults.standard.double(forKey: Self.longitudeKey)
            )
            coordinate = point
            placeName = UserDefaults.standard.string(forKey: Self.placeKey)
            lastDelivered = CLLocation(latitude: point.latitude, longitude: point.longitude)
        }
        // Names saved by older versions have no position, so they are looked up again.
        if UserDefaults.standard.object(forKey: Self.placeLatitudeKey) != nil {
            placePoint = GeoPoint(
                latitude: UserDefaults.standard.double(forKey: Self.placeLatitudeKey),
                longitude: UserDefaults.standard.double(forKey: Self.placeLongitudeKey)
            )
        }
    }

    func start() {
        manager.delegate = self
        manager.desiredAccuracy = kCLLocationAccuracyKilometer
        manager.distanceFilter = 500
        apply(manager.authorizationStatus)
        if access == .notDetermined {
            manager.requestWhenInUseAuthorization()
        }
    }

    func requestOneShot() {
        guard access == .authorized else { return }
        manager.requestLocation()
    }

    /// Where the phone is now, or its last known position if iOS does not answer in time.
    func currentCoordinate() async throws -> GeoPoint? {
        if let coordinate {
            let isRecent = lastFix.map { Date().timeIntervalSince($0) < 60 } ?? false
            // When In Use access gets no new position in the background.
            if isRecent || access != .authorized || UIApplication.shared.applicationState == .background {
                return coordinate
            }
        }
        let asked = Date()
        requestOneShot()
        // Waits less when there is a position to fall back on.
        for _ in 0 ..< (coordinate == nil ? 32 : 20) {
            try await Task.sleep(nanoseconds: 250_000_000)
            if let lastFix, lastFix >= asked { break }
        }
        return coordinate
    }

    private func apply(_ status: CLAuthorizationStatus) {
        switch status {
        case .authorizedAlways, .authorizedWhenInUse:
            setAccess(.authorized)
            manager.requestLocation()
            manager.startMonitoringSignificantLocationChanges()
        case .denied, .restricted:
            setAccess(.denied)
        case .notDetermined:
            setAccess(.notDetermined)
        @unknown default:
            setAccess(.notDetermined)
        }
    }

    private func setAccess(_ access: LocationAccess) {
        guard self.access != access else { return }
        self.access = access
        onAccess?(access)
    }

    private func handle(_ locations: [CLLocation]) {
        guard let location = locations.last else { return }
        let moved = lastDelivered.map { location.distance(from: $0) } ?? .greatestFiniteMagnitude
        let point = GeoPoint(latitude: location.coordinate.latitude, longitude: location.coordinate.longitude)
        coordinate = point
        lastFix = Date()
        UserDefaults.standard.set(point.latitude, forKey: Self.latitudeKey)
        UserDefaults.standard.set(point.longitude, forKey: Self.longitudeKey)
        guard moved > 300 else { return }
        lastDelivered = location
        onLocation?(point)
    }

    /// City name for a forecast. Uses the saved name only near where it was looked up.
    func resolvedPlace(near point: GeoPoint) async -> String {
        if let placeName, !placeName.isEmpty, let placePoint, placePoint.isNear(point) {
            return placeName
        }
        let location = CLLocation(latitude: point.latitude, longitude: point.longitude)
        let name = await Self.placeName(for: location)
        // An old city's name would be wrong here, so leave it out and try again next time.
        guard let name, !name.isEmpty else { return "" }
        placeName = name
        placePoint = point
        UserDefaults.standard.set(name, forKey: Self.placeKey)
        UserDefaults.standard.set(point.latitude, forKey: Self.placeLatitudeKey)
        UserDefaults.standard.set(point.longitude, forKey: Self.placeLongitudeKey)
        return name
    }

    private static func placeName(for location: CLLocation) async -> String? {
        guard let request = MKReverseGeocodingRequest(location: location) else { return nil }
        guard let item = try? await request.mapItems.first else { return nil }
        if let city = item.addressRepresentations?.cityName, !city.isEmpty {
            return city
        }
        if let short = item.address?.shortAddress, !short.isEmpty {
            return short
        }
        return item.addressRepresentations?.regionName
    }
}

extension LocationProvider: CLLocationManagerDelegate {
    nonisolated func locationManagerDidChangeAuthorization(_ manager: CLLocationManager) {
        let status = manager.authorizationStatus
        MainActor.assumeIsolated { self.apply(status) }
    }

    nonisolated func locationManager(_ manager: CLLocationManager, didUpdateLocations locations: [CLLocation]) {
        MainActor.assumeIsolated { self.handle(locations) }
    }

    nonisolated func locationManager(_ manager: CLLocationManager, didFailWithError error: Error) {
        _ = error
    }
}
