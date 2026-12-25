import SwiftUI

/// Post-SN-verification legal disclaimer & User License Agreement gate.
/// User must tap "Yes" to enter the main tool; tapping "No" exits the app immediately.
struct DisclaimerView: View {
    let onAccept: () -> Void
    let onDecline: () -> Void

    private var agreementItems: [(number: String, text: String, emphasized: Bool)] {
        [
            ("1.", "No illegal activities.", true),
            ("2.", "Do not use this Software in case of lost or stolen mobile phones.", true),
            ("3.", "Violators may be prosecuted.", false),
            ("4.", "Failure to comply may result in account suspension or termination.", false),
            ("5.", "You must consult local laws to determine applicable restrictions before using this Software.", false),
            ("6.", "You agree that you are solely responsible for any illegal use of the Software and the consequences of such use.", false),
            ("7.", "We are not responsible for misuse of the Software or any violation of the terms and conditions of the legal agreement or local laws in your country.", false)
        ]
    }

    var body: some View {
        ZStack {
            Color(red: 0.95, green: 0.96, blue: 0.985)
                .ignoresSafeArea()

            VStack(spacing: 0) {
                ScrollView(showsIndicators: true) {
                    VStack(spacing: 16) {
                        // Header Card
                        VStack(spacing: 12) {
                            HStack(spacing: 12) {
                                ZStack {
                                    RoundedRectangle(cornerRadius: 15, style: .continuous)
                                        .fill(Color.white.opacity(0.18))
                                        .frame(width: 52, height: 52)
                                    Image(systemName: "exclamationmark.shield.fill")
                                        .font(.system(size: 26, weight: .bold))
                                        .foregroundStyle(Color(red: 1.0, green: 0.84, blue: 0.30))
                                }

                                VStack(alignment: .leading, spacing: 3) {
                                    Text("Disclaimer")
                                        .font(.system(size: 22, weight: .bold, design: .rounded))
                                        .foregroundStyle(.white)
                                    Text("\(BuildInfo.displayName) · iCloud Unlock & Technician Support")
                                        .font(.system(size: 12, weight: .medium))
                                        .foregroundStyle(Color.white.opacity(0.85))
                                        .lineLimit(2)
                                }

                                Spacer()
                            }
                        }
                        .padding(18)
                        .background(
                            RoundedRectangle(cornerRadius: 20, style: .continuous)
                                .fill(
                                    LinearGradient(
                                        colors: [
                                            Color(red: 0.14, green: 0.17, blue: 0.25),
                                            Color(red: 0.22, green: 0.26, blue: 0.36)
                                        ],
                                        startPoint: .topLeading,
                                        endPoint: .bottomTrailing
                                    )
                                )
                        )
                        .shadow(color: Color.black.opacity(0.16), radius: 10, y: 4)

                        // Main Disclaimer Notice Card
                        VStack(alignment: .leading, spacing: 10) {
                            Text("Dear User,")
                                .font(.system(size: 15, weight: .bold))
                                .foregroundStyle(Color(red: 0.10, green: 0.12, blue: 0.18))

                            Text("The developer of \(BuildInfo.displayName) is not responsible for any illegal acts caused by the misuse of the software.")
                                .font(.system(size: 13.5, weight: .medium))
                                .foregroundStyle(Color(red: 0.22, green: 0.25, blue: 0.32))
                                .fixedSize(horizontal: false, vertical: true)

                            Text("In addition, you should understand that this Software is intended for mobile phone, legitimate iCloud unlock/hide, and technician support.")
                                .font(.system(size: 13.5, weight: .medium))
                                .foregroundStyle(Color(red: 0.22, green: 0.25, blue: 0.32))
                                .fixedSize(horizontal: false, vertical: true)

                            HStack(alignment: .top, spacing: 8) {
                                Image(systemName: "exclamationmark.triangle.fill")
                                    .font(.system(size: 14, weight: .bold))
                                    .foregroundStyle(Color(red: 0.85, green: 0.18, blue: 0.22))
                                    .padding(.top, 1)

                                Text("Therefore, we strictly prohibit the use of this Software in illegal cases.")
                                    .font(.system(size: 13.5, weight: .bold))
                                    .foregroundStyle(Color(red: 0.78, green: 0.12, blue: 0.18))
                                    .fixedSize(horizontal: false, vertical: true)
                            }
                            .padding(12)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .background(
                                RoundedRectangle(cornerRadius: 12, style: .continuous)
                                    .fill(Color(red: 0.96, green: 0.22, blue: 0.26).opacity(0.09))
                                    .overlay(
                                        RoundedRectangle(cornerRadius: 12, style: .continuous)
                                            .stroke(Color(red: 0.90, green: 0.20, blue: 0.25).opacity(0.28), lineWidth: 1)
                                    )
                            )
                        }
                        .padding(16)
                        .background(
                            RoundedRectangle(cornerRadius: 18, style: .continuous)
                                .fill(Color.white)
                                .overlay(
                                    RoundedRectangle(cornerRadius: 18, style: .continuous)
                                        .stroke(Color.black.opacity(0.06), lineWidth: 1)
                                )
                        )
                        .shadow(color: Color.black.opacity(0.04), radius: 8, y: 2)

                        // User License Agreement Card
                        VStack(alignment: .leading, spacing: 11) {
                            HStack(spacing: 6) {
                                Image(systemName: "doc.text.fill")
                                    .font(.system(size: 14, weight: .bold))
                                    .foregroundStyle(Color(red: 0.10, green: 0.38, blue: 0.82))
                                Text("User License Agreement:")
                                    .font(.system(size: 15, weight: .bold))
                                    .foregroundStyle(Color(red: 0.10, green: 0.12, blue: 0.18))
                            }
                            .padding(.bottom, 2)

                            ForEach(agreementItems, id: \.number) { item in
                                HStack(alignment: .top, spacing: 8) {
                                    Text(item.number)
                                        .font(.system(size: 13.5, weight: .bold, design: .monospaced))
                                        .foregroundStyle(
                                            item.emphasized
                                                ? Color(red: 0.82, green: 0.16, blue: 0.22)
                                                : Color(red: 0.10, green: 0.38, blue: 0.82)
                                        )
                                        .frame(width: 22, alignment: .leading)

                                    Text(item.text)
                                        .font(.system(size: 13.5, weight: item.emphasized ? .semibold : .regular))
                                        .foregroundStyle(
                                            item.emphasized
                                                ? Color(red: 0.14, green: 0.16, blue: 0.22)
                                                : Color(red: 0.24, green: 0.28, blue: 0.36)
                                        )
                                        .fixedSize(horizontal: false, vertical: true)
                                }
                            }
                        }
                        .padding(16)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .background(
                            RoundedRectangle(cornerRadius: 18, style: .continuous)
                                .fill(Color.white)
                                .overlay(
                                    RoundedRectangle(cornerRadius: 18, style: .continuous)
                                        .stroke(Color.black.opacity(0.06), lineWidth: 1)
                                )
                        )
                        .shadow(color: Color.black.opacity(0.04), radius: 8, y: 2)
                    }
                    .padding(.horizontal, 16)
                    .padding(.top, 16)
                    .padding(.bottom, 20)
                }

                // Bottom Confirmation Bar
                VStack(spacing: 12) {
                    Text("Do you agree to the Disclaimer and User License Agreement?")
                        .font(.system(size: 12.5, weight: .semibold))
                        .foregroundStyle(Color(red: 0.30, green: 0.34, blue: 0.42))
                        .multilineTextAlignment(.center)

                    HStack(spacing: 12) {
                        Button(action: onDecline) {
                            HStack(spacing: 6) {
                                Image(systemName: "xmark.circle.fill")
                                    .font(.system(size: 16, weight: .bold))
                                Text("No")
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
                                                Color(red: 0.86, green: 0.20, blue: 0.26),
                                                Color(red: 0.74, green: 0.14, blue: 0.20)
                                            ],
                                            startPoint: .leading,
                                            endPoint: .trailing
                                        )
                                    )
                            )
                            .shadow(color: Color(red: 0.82, green: 0.18, blue: 0.24).opacity(0.28), radius: 6, y: 3)
                        }
                        .buttonStyle(.plain)

                        Button(action: onAccept) {
                            HStack(spacing: 6) {
                                Image(systemName: "checkmark.circle.fill")
                                    .font(.system(size: 16, weight: .bold))
                                Text("Yes")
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
                            .shadow(color: Color(red: 0.08, green: 0.68, blue: 0.45).opacity(0.28), radius: 6, y: 3)
                        }
                        .buttonStyle(.plain)
                    }
                }
                .padding(.horizontal, 16)
                .padding(.top, 12)
                .padding(.bottom, 16)
                .background(
                    Color.white
                        .shadow(color: Color.black.opacity(0.06), radius: 10, y: -3)
                        .ignoresSafeArea(edges: .bottom)
                )
            }
        }
    }
}
