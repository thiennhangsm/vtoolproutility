import SwiftUI

enum Theme {
    static let midnight = Color(hex: 0x07040F)
    static let royal = Color(hex: 0x1A0A2E)
    static let gradientMid = Color(hex: 0x5B1A8C)
    static let electricViolet = Color(hex: 0x9B30FF)
    static let periwinkle = Color(hex: 0xB24BF3)
    static let softLavender = Color(hex: 0xD4A5FF)
    static let softLavenderLight = Color(hex: 0xE8CCFF)
    static let neonMagenta = Color(hex: 0xFF3DCE)
    static let electricSky = Color(hex: 0x00E8FF)
    static let iceLavender = Color(hex: 0xF0E6FF)
    static let iceWhite = Color(hex: 0xFFF8FF)
    static let zipSilver = Color(hex: 0xC0B8D0)

    static var iridescentBorder: LinearGradient {
        LinearGradient(
            colors: [iceWhite.opacity(0.90), neonMagenta.opacity(0.75), electricViolet.opacity(0.65), electricSky.opacity(0.90)],
            startPoint: .topLeading, endPoint: .bottomTrailing
        )
    }

    static var chromeText: LinearGradient {
        LinearGradient(
            colors: [iceWhite, softLavenderLight, electricSky.opacity(0.95)],
            startPoint: .top,
            endPoint: .bottom
        )
    }

    static var actionGradient: LinearGradient {
        LinearGradient(colors: [neonMagenta, electricViolet, electricSky], startPoint: .topLeading, endPoint: .bottomTrailing)
    }

    static var taglineTracking: CGFloat { BuildInfo.uiTaglineTracking }

    static var logoGlassStroke: LinearGradient {
        LinearGradient(
            colors: [electricSky.opacity(0.95), neonMagenta.opacity(0.85), electricViolet.opacity(0.75), electricSky.opacity(0.55)],
            startPoint: .topLeading, endPoint: .bottomTrailing
        )
    }

    static var accentGlow: Color {
        neonMagenta
    }

    static var backgroundDepth: Color {
        Color(hex: 0x120818)
    }
}

extension Color {
    init(hex: UInt32) {
        self.init(
            .sRGB,
            red: Double((hex >> 16) & 0xFF) / 255,
            green: Double((hex >> 8) & 0xFF) / 255,
            blue: Double(hex & 0xFF) / 255,
            opacity: 1
        )
    }
}

struct LiquidGlassBackground: View {
    private static let starPoints: [(CGFloat, CGFloat, CGFloat)] = [
        (0.14, 0.12, 2.2), (0.82, 0.16, 1.8), (0.68, 0.08, 2.6),
        (0.25, 0.34, 1.5), (0.88, 0.42, 2.0), (0.12, 0.66, 2.2),
        (0.76, 0.72, 1.8), (0.38, 0.85, 2.4), (0.90, 0.88, 1.6)
    ]

    var body: some View {
        ZStack {
            LinearGradient(
                colors: [Theme.midnight, Theme.royal, Theme.backgroundDepth.opacity(0.94), Theme.midnight],
                startPoint: .topLeading,
                endPoint: .bottomTrailing
            )

            FlavorHeroLayers.layers

            backgroundOrnaments

            starfield
        }
        .ignoresSafeArea()
    }

    private var backgroundOrnaments: some View {
        ZStack {
            RoundedRectangle(cornerRadius: 68, style: .continuous)
                .stroke(
                    LinearGradient(
                        colors: ornamentStrokePair,
                        startPoint: .topLeading,
                        endPoint: .bottomTrailing
                    ),
                    lineWidth: 2
                )
                .background(
                    RoundedRectangle(cornerRadius: 68, style: .continuous)
                        .fill(Theme.electricViolet.opacity(0.07))
                )
                .frame(width: 340, height: 340)
                .rotationEffect(.degrees(22))
                .offset(x: 110, y: -230)
                .blur(radius: 1.5)

            RoundedRectangle(cornerRadius: 64, style: .continuous)
                .stroke(
                    LinearGradient(
                        colors: ornamentStrokePair.reversed(),
                        startPoint: .topTrailing,
                        endPoint: .bottomLeading
                    ),
                    lineWidth: 1.5
                )
                .frame(width: 300, height: 300)
                .rotationEffect(.degrees(-18))
                .offset(x: -130, y: 270)
                .blur(radius: 1.5)

            Circle()
                .fill(Theme.electricViolet.opacity(0.50))
                .frame(width: 360, height: 360)
                .blur(radius: 140)
                .offset(x: -120, y: -280)

            Circle()
                .fill(Theme.electricSky.opacity(0.40))
                .frame(width: 330, height: 330)
                .blur(radius: 145)
                .offset(x: 160, y: 300)

            Circle()
                .fill(Theme.accentGlow.opacity(0.28))
                .frame(width: 260, height: 260)
                .blur(radius: 120)
                .offset(x: 100, y: -80)

            Circle()
                .fill(Theme.gradientMid.opacity(0.30))
                .frame(width: 280, height: 280)
                .blur(radius: 130)
                .offset(x: -150, y: 160)
        }
    }

    private var ornamentStrokePair: [Color] {
        [Theme.neonMagenta.opacity(0.35), Theme.electricSky.opacity(0.28)]
    }

    private var starfield: some View {
        GeometryReader { geo in
            ForEach(0..<Self.starPoints.count, id: \.self) { i in
                let p = Self.starPoints[i]
                Circle()
                    .fill(i % 2 == 0 ? Theme.iceWhite.opacity(0.70) : Theme.electricSky.opacity(0.55))
                    .frame(width: p.2, height: p.2)
                    .shadow(color: Theme.accentGlow.opacity(0.30), radius: 4)
                    .position(x: geo.size.width * p.0, y: geo.size.height * p.1)
            }
        }
        .allowsHitTesting(false)
    }
}

struct LiquidGlassCardModifier: ViewModifier {
    var cornerRadius: CGFloat = 24
    var glowColor: Color = Theme.electricViolet

    func body(content: Content) -> some View {
        content
            .background(
                ZStack {
                    RoundedRectangle(cornerRadius: cornerRadius, style: .continuous)
                        .fill(.ultraThinMaterial)

                    RoundedRectangle(cornerRadius: cornerRadius, style: .continuous)
                        .fill(cardFillGradient)

                    RoundedRectangle(cornerRadius: cornerRadius, style: .continuous)
                        .fill(
                            LinearGradient(
                                colors: [Theme.iceWhite.opacity(0.22), .clear],
                                startPoint: .top,
                                endPoint: .center
                            )
                        )
                        .padding(1)
                }
            )
            .overlay(
                RoundedRectangle(cornerRadius: cornerRadius, style: .continuous)
                    .stroke(Theme.iridescentBorder, lineWidth: 1.35)
            )
            .overlay(
                RoundedRectangle(cornerRadius: cornerRadius - 2, style: .continuous)
                    .stroke(Theme.electricSky.opacity(0.22), lineWidth: 0.5)
                    .padding(2)
            )
            .shadow(color: glowColor.opacity(0.35), radius: 20, y: 10)
            .shadow(color: Theme.accentGlow.opacity(0.16), radius: 12, y: 4)
            .shadow(color: Theme.electricSky.opacity(0.14), radius: 6, y: 2)
    }

    private var cardFillGradient: LinearGradient {
        LinearGradient(
            colors: [Theme.iceWhite.opacity(0.16), Theme.electricViolet.opacity(0.10), Theme.neonMagenta.opacity(0.06), Theme.electricSky.opacity(0.08)],
            startPoint: .topLeading, endPoint: .bottomTrailing
        )
    }
}

extension View {
    func liquidGlassCard(cornerRadius: CGFloat = 24, glow: Color = Theme.electricViolet) -> some View {
        modifier(LiquidGlassCardModifier(cornerRadius: cornerRadius, glowColor: glow))
    }
}

struct BrandLogoChrome: ViewModifier {
    var size: CGFloat = 62
    var cornerRadius: CGFloat = 18

    func body(content: Content) -> some View {
        content
            .frame(width: size, height: size)
            .clipShape(RoundedRectangle(cornerRadius: cornerRadius, style: .continuous))
            .overlay(
                RoundedRectangle(cornerRadius: cornerRadius, style: .continuous)
                    .stroke(Theme.logoGlassStroke, lineWidth: 2)
            )
            .overlay(
                RoundedRectangle(cornerRadius: cornerRadius - 2, style: .continuous)
                    .stroke(Theme.iceWhite.opacity(0.30), lineWidth: 0.75)
                    .padding(2)
            )
        .shadow(color: Theme.accentGlow.opacity(0.50), radius: 16, y: 5)
        .shadow(color: Theme.electricSky.opacity(0.40), radius: 10, y: 2)
    }
}

extension View {
    func brandLogoChrome(size: CGFloat = 62, cornerRadius: CGFloat = 18) -> some View {
        modifier(BrandLogoChrome(size: size, cornerRadius: cornerRadius))
    }
}