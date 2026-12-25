import CoreImage
import SwiftUI
import UIKit

/// Modern registration gate UI (Serial-based), styled to match V-Tool.
struct RegistrationCheckSheet: View {
    @Environment(\.dismiss) private var dismiss

    let deviceId: String
    let identityMissing: Bool
    let isChecking: Bool
    let isRegistered: Bool
    var networkErrorText: String = ""
    var deniedDetailText: String = ""
    @Binding var showQR: Bool
    let hotDiagLine: String
    let worDiagLine: String
    let onCopy: () -> Void
    let onPaste: () -> Void
    let onCheckAgain: () -> Void
    /// When false (launch gate), hide Close — user stays here until registered.
    let allowsDismiss: Bool

    @State private var copiedFeedback = false

    private var idLabel: String {
        VToolServeConfig.registrationUsesHardwareSerial ? "Serial" : "UDID"
    }

    private var displayId: String {
        let trimmed = deviceId.trimmingCharacters(in: .whitespacesAndNewlines)
        if !trimmed.isEmpty, trimmed != "—" { return trimmed }
        return "—"
    }

    private var badgeText: String {
        if isChecking { return "CHECKING" }
        if isRegistered { return "VERIFIED" }
        if identityMissing || displayId == "—" { return "NO SERIAL" }
        if !networkErrorText.isEmpty { return "OFFLINE / ERROR" }
        return "UNREGISTERED"
    }

    private var badgeColor: Color {
        if isChecking { return Color(red: 0.96, green: 0.72, blue: 0.16) }
        if isRegistered { return Color(red: 0.10, green: 0.76, blue: 0.48) }
        return Color(red: 0.94, green: 0.30, blue: 0.34)
    }

    private var statusIcon: String {
        if isChecking { return "clock.arrow.circlepath" }
        if isRegistered { return "checkmark.shield.fill" }
        if identityMissing || displayId == "—" { return "exclamationmark.triangle.fill" }
        return "xmark.shield.fill"
    }

    private var statusText: String {
        if isChecking {
            if displayId == "—" {
                return "Detecting device serial…"
            }
            return "Verifying license with server…"
        }
        if identityMissing || displayId == "—" {
            return "Serial not detected. Paste Serial from Settings → General → About."
        }
        if isRegistered {
            return "License verified. Opening \(BuildInfo.displayName)…"
        }
        if !networkErrorText.isEmpty {
            return "Could not reach license server (\(networkErrorText)). Check network and tap Check Registration."
        }
        if !deniedDetailText.isEmpty,
           deniedDetailText.lowercased() != "unregistered",
           deniedDetailText.lowercased() != "not_registered",
           deniedDetailText.lowercased() != "not registered" {
            return "This device is not registered yet (\(deniedDetailText.prefix(80))). Copy your \(idLabel) and register to continue."
        }
        return "This device is not registered yet. Copy your \(idLabel) and register to continue."
    }

    private var statusColor: Color {
        if isChecking { return Color(red: 0.36, green: 0.42, blue: 0.56) }
        if isRegistered { return Color(red: 0.06, green: 0.62, blue: 0.40) }
        return Color(red: 0.85, green: 0.22, blue: 0.28)
    }

    var body: some View {
        ZStack {
            Color(red: 0.95, green: 0.96, blue: 0.985)
                .ignoresSafeArea()

            ScrollView(showsIndicators: false) {
                VStack(spacing: 18) {
                    // Header Hero Card
                    VStack(spacing: 14) {
                        HStack(spacing: 12) {
                            Image(BuildInfo.brandLogoAsset)
                                .resizable()
                                .scaledToFill()
                                .frame(width: 56, height: 56)
                                .clipShape(RoundedRectangle(cornerRadius: 15, style: .continuous))
                                .overlay(
                                    RoundedRectangle(cornerRadius: 15, style: .continuous)
                                        .stroke(Color.white.opacity(0.32), lineWidth: 1.2)
                                )
                                .shadow(color: Color.black.opacity(0.18), radius: 8, y: 4)

                            VStack(alignment: .leading, spacing: 4) {
                                HStack(spacing: 6) {
                                    Text(BuildInfo.displayName)
                                        .font(.system(size: 22, weight: .bold, design: .rounded))
                                        .foregroundStyle(.white)
                                    Text("V4.0")
                                        .font(.system(size: 11, weight: .bold, design: .rounded))
                                        .foregroundStyle(.white)
                                        .padding(.horizontal, 7)
                                        .padding(.vertical, 2)
                                        .background(Capsule().fill(Color.white.opacity(0.22)))
                                }
                                Text("License Verification")
                                    .font(.system(size: 13, weight: .medium))
                                    .foregroundStyle(Color.white.opacity(0.84))
                                Text("\(DeviceInfo.modelName) · iOS \(UIDevice.current.systemVersion)")
                                    .font(.system(size: 11, weight: .medium))
                                    .foregroundStyle(Color.white.opacity(0.72))
                                    .lineLimit(1)
                            }

                            Spacer()
                        }

                        HStack {
                            HStack(spacing: 6) {
                                Circle()
                                    .fill(badgeColor)
                                    .frame(width: 8, height: 8)
                                Text(badgeText)
                                    .font(.system(size: 11, weight: .bold, design: .monospaced))
                                    .foregroundStyle(.white)
                            }
                            .padding(.horizontal, 12)
                            .padding(.vertical, 6)
                            .background(Capsule().fill(Color.white.opacity(0.16)))

                            Spacer()

                            if allowsDismiss {
                                Button("Close") { dismiss() }
                                    .font(.system(size: 12, weight: .semibold))
                                    .foregroundStyle(.white.opacity(0.9))
                                    .padding(.horizontal, 12)
                                    .padding(.vertical, 6)
                                    .background(Capsule().fill(Color.white.opacity(0.16)))
                            }
                        }
                    }
                    .padding(18)
                    .background(
                        RoundedRectangle(cornerRadius: 22, style: .continuous)
                            .fill(
                                LinearGradient(
                                    colors: [
                                        Color(red: 0.04, green: 0.22, blue: 0.56),
                                        Color(red: 0.13, green: 0.43, blue: 0.84),
                                        Color(red: 0.28, green: 0.26, blue: 0.78)
                                    ],
                                    startPoint: .topLeading,
                                    endPoint: .bottomTrailing
                                )
                            )
                    )
                    .shadow(color: Color(red: 0.08, green: 0.28, blue: 0.68).opacity(0.28), radius: 14, y: 6)

                    // Serial Card
                    VStack(alignment: .leading, spacing: 14) {
                        HStack {
                            Label("Device \(idLabel)", systemImage: "cpu")
                                .font(.system(size: 13, weight: .bold))
                                .foregroundStyle(Color(red: 0.14, green: 0.16, blue: 0.22))
                            Spacer()
                            if displayId != "—" {
                                Button {
                                    withAnimation(.easeInOut(duration: 0.2)) {
                                        showQR.toggle()
                                    }
                                } label: {
                                    HStack(spacing: 4) {
                                        Image(systemName: "qrcode")
                                        Text(showQR ? "Hide QR" : "QR Code")
                                    }
                                    .font(.system(size: 11, weight: .semibold))
                                    .foregroundStyle(Color(red: 0.13, green: 0.43, blue: 0.84))
                                    .padding(.horizontal, 10)
                                    .padding(.vertical, 5)
                                    .background(
                                        Capsule().fill(Color(red: 0.13, green: 0.43, blue: 0.84).opacity(0.10))
                                    )
                                }
                                .buttonStyle(.plain)
                            }
                        }

                        Text(displayId)
                            .font(.system(size: 18, weight: .bold, design: .monospaced))
                            .foregroundStyle(Color(red: 0.10, green: 0.12, blue: 0.18))
                            .multilineTextAlignment(.center)
                            .frame(maxWidth: .infinity)
                            .padding(.vertical, 16)
                            .padding(.horizontal, 14)
                            .background(
                                RoundedRectangle(cornerRadius: 14, style: .continuous)
                                    .fill(Color(red: 0.94, green: 0.955, blue: 0.985))
                                    .overlay(
                                        RoundedRectangle(cornerRadius: 14, style: .continuous)
                                            .stroke(Color(red: 0.13, green: 0.43, blue: 0.84).opacity(0.18), lineWidth: 1)
                                    )
                            )

                        if showQR, displayId != "—" {
                            VStack(spacing: 8) {
                                if let qr = Self.qrImage(for: displayId) {
                                    Image(uiImage: qr)
                                        .interpolation(.none)
                                        .resizable()
                                        .scaledToFit()
                                        .frame(width: 172, height: 172)
                                        .padding(14)
                                        .background(
                                            RoundedRectangle(cornerRadius: 16, style: .continuous)
                                                .fill(Color.white)
                                        )
                                        .overlay(
                                            RoundedRectangle(cornerRadius: 16, style: .continuous)
                                                .stroke(Color.black.opacity(0.08), lineWidth: 1)
                                        )
                                }
                                Text("Scan to copy \(idLabel)")
                                    .font(.system(size: 11, weight: .medium))
                                    .foregroundStyle(Color(red: 0.50, green: 0.54, blue: 0.62))
                            }
                            .frame(maxWidth: .infinity)
                            .padding(.top, 4)
                        }

                        // Action Buttons
                        Button {
                            onCopy()
                            copiedFeedback = true
                            DispatchQueue.main.asyncAfter(deadline: .now() + 1.6) {
                                copiedFeedback = false
                            }
                        } label: {
                            HStack(spacing: 8) {
                                Image(systemName: copiedFeedback ? "checkmark" : "doc.on.doc")
                                    .font(.system(size: 15, weight: .bold))
                                Text(copiedFeedback ? "Copied \(idLabel)" : "Copy \(idLabel)")
                                    .font(.system(size: 16, weight: .bold))
                            }
                            .foregroundStyle(.white)
                            .frame(maxWidth: .infinity)
                            .padding(.vertical, 14)
                            .background(
                                RoundedRectangle(cornerRadius: 14, style: .continuous)
                                    .fill(
                                        LinearGradient(
                                            colors: [
                                                Color(red: 0.08, green: 0.36, blue: 0.80),
                                                Color(red: 0.22, green: 0.52, blue: 0.96)
                                            ],
                                            startPoint: .leading,
                                            endPoint: .trailing
                                        )
                                    )
                            )
                            .shadow(color: Color(red: 0.13, green: 0.43, blue: 0.84).opacity(0.28), radius: 8, y: 4)
                        }
                        .buttonStyle(.plain)
                        .disabled(displayId == "—")
                        .opacity(displayId == "—" ? 0.55 : 1.0)

                        Button(action: onCheckAgain) {
                            HStack(spacing: 8) {
                                if isChecking {
                                    ProgressView()
                                        .tint(.white)
                                } else {
                                    Image(systemName: "arrow.clockwise")
                                        .font(.system(size: 15, weight: .bold))
                                }
                                Text(isChecking ? "Checking..." : "Check Registration")
                                    .font(.system(size: 16, weight: .bold))
                            }
                            .foregroundStyle(.white)
                            .frame(maxWidth: .infinity)
                            .padding(.vertical, 14)
                            .background(
                                RoundedRectangle(cornerRadius: 14, style: .continuous)
                                    .fill(
                                        LinearGradient(
                                            colors: [
                                                Color(red: 0.06, green: 0.64, blue: 0.42),
                                                Color(red: 0.10, green: 0.74, blue: 0.50)
                                            ],
                                            startPoint: .leading,
                                            endPoint: .trailing
                                        )
                                    )
                            )
                            .shadow(color: Color(red: 0.08, green: 0.68, blue: 0.45).opacity(0.25), radius: 8, y: 4)
                        }
                        .buttonStyle(.plain)
                        .disabled(isChecking)

                        if identityMissing || displayId == "—" {
                            Button(action: onPaste) {
                                HStack(spacing: 6) {
                                    Image(systemName: "doc.on.clipboard")
                                    Text("Paste \(idLabel)")
                                }
                                .font(.system(size: 14, weight: .semibold))
                                .foregroundStyle(Color(red: 0.42, green: 0.25, blue: 0.85))
                                .frame(maxWidth: .infinity)
                                .padding(.vertical, 11)
                                .background(
                                    RoundedRectangle(cornerRadius: 12, style: .continuous)
                                        .fill(Color(red: 0.42, green: 0.25, blue: 0.85).opacity(0.09))
                                )
                            }
                            .buttonStyle(.plain)
                        }
                    }
                    .padding(16)
                    .background(
                        RoundedRectangle(cornerRadius: 20, style: .continuous)
                            .fill(Color.white)
                            .overlay(
                                RoundedRectangle(cornerRadius: 20, style: .continuous)
                                    .stroke(Color.black.opacity(0.06), lineWidth: 1)
                            )
                    )
                    .shadow(color: Color.black.opacity(0.05), radius: 10, y: 3)

                    // Status Banner
                    HStack(alignment: .top, spacing: 10) {
                        Image(systemName: statusIcon)
                            .font(.system(size: 18, weight: .semibold))
                            .foregroundStyle(statusColor)
                            .padding(.top, 1)

                        VStack(alignment: .leading, spacing: 3) {
                            Text(isRegistered ? "Authorized" : (isChecking ? "Please wait" : (!networkErrorText.isEmpty ? "Connection Error" : "Activation Required")))
                                .font(.system(size: 13, weight: .bold))
                                .foregroundStyle(statusColor)
                            Text(statusText)
                                .font(.system(size: 12))
                                .foregroundStyle(Color(red: 0.34, green: 0.38, blue: 0.46))
                        }
                        Spacer(minLength: 0)
                    }
                    .padding(14)
                    .background(
                        RoundedRectangle(cornerRadius: 16, style: .continuous)
                            .fill(statusColor.opacity(0.08))
                            .overlay(
                                RoundedRectangle(cornerRadius: 16, style: .continuous)
                                    .stroke(statusColor.opacity(0.22), lineWidth: 1)
                            )
                    )

                    // Designer Footer
                    VStack(spacing: 5) {
                        Text("DESIGNED BY")
                            .font(.system(size: 10, weight: .semibold, design: .rounded))
                            .letterSpacing(2.4)
                            .foregroundStyle(Color(red: 0.50, green: 0.54, blue: 0.62))

                        Text("V-Tool")
                            .font(.custom("Snell Roundhand", size: 26).weight(.bold))
                            .foregroundStyle(
                                LinearGradient(
                                    colors: [
                                        Color(red: 0.06, green: 0.28, blue: 0.68),
                                        Color(red: 0.22, green: 0.48, blue: 0.92),
                                        Color(red: 0.42, green: 0.25, blue: 0.85)
                                    ],
                                    startPoint: .leading,
                                    endPoint: .trailing
                                )
                            )

                        Text("© 2026 \(BuildInfo.displayName) · All Rights Reserved")
                            .font(.system(size: 10, weight: .medium))
                            .foregroundStyle(Color(red: 0.56, green: 0.59, blue: 0.67))
                    }
                    .padding(.top, 8)
                }
                .padding(.horizontal, 18)
                .padding(.top, 14)
                .padding(.bottom, 28)
            }
        }
    }

    private static func qrImage(for string: String) -> UIImage? {
        let data = Data(string.utf8)
        guard let filter = CIFilter(name: "CIQRCodeGenerator") else { return nil }
        filter.setValue(data, forKey: "inputMessage")
        filter.setValue("M", forKey: "inputCorrectionLevel")
        guard let output = filter.outputImage else { return nil }
        let scaled = output.transformed(by: CGAffineTransform(scaleX: 8, y: 8))
        let context = CIContext()
        guard let cg = context.createCGImage(scaled, from: scaled.extent) else { return nil }
        return UIImage(cgImage: cg)
    }
}
