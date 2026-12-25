import SwiftUI

/// Soft background shapes behind the V-Tool glass UI.
enum FlavorHeroLayers {
    @ViewBuilder
    static var layers: some View {
        ZStack {
            glassSquircle(size: 380, corner: 72, rotation: 14, offset: CGSize(width: 95, height: -220))
            glassSquircle(size: 320, corner: 64, rotation: -11, offset: CGSize(width: -115, height: 240))
            glassSquircle(size: 260, corner: 58, rotation: 8, offset: CGSize(width: 130, height: 80), inner: true)
        }
    }

    private static func glassSquircle(
        size: CGFloat,
        corner: CGFloat,
        rotation: Double,
        offset: CGSize,
        inner: Bool = false
    ) -> some View {
        RoundedRectangle(cornerRadius: corner, style: .continuous)
            .stroke(Theme.logoGlassStroke, lineWidth: inner ? 1.2 : 2)
            .background(
                RoundedRectangle(cornerRadius: corner, style: .continuous)
                    .fill(
                        LinearGradient(
                            colors: [
                                Theme.electricViolet.opacity(inner ? 0.10 : 0.14),
                                Theme.electricSky.opacity(0.06),
                                Theme.royal.opacity(0.20)
                            ],
                            startPoint: .topLeading,
                            endPoint: .bottomTrailing
                        )
                    )
            )
            .frame(width: size, height: size)
            .rotationEffect(.degrees(rotation))
            .offset(x: offset.width, y: offset.height)
            .blur(radius: inner ? 0 : 0.5)
            .opacity(inner ? 0.85 : 0.95)
    }
}