import CoreGraphics

struct FiveFingerGrab {
    private var spread: CGFloat?
    private var finished = false

    mutating func update(_ touches: [CGPoint]) -> Bool {
        if touches.isEmpty {
            self = FiveFingerGrab()
            return false
        }
        guard !finished else { return false }
        guard touches.count == 5 else {
            finished = spread != nil || touches.count > 5
            return false
        }

        let center = touches.reduce(CGPoint.zero) { sum, point in
            CGPoint(x: sum.x + point.x / 5, y: sum.y + point.y / 5)
        }
        let radius = (touches.reduce(CGFloat.zero) { sum, point in
            let dx = point.x - center.x, dy = point.y - center.y
            return sum + dx * dx + dy * dy
        } / 5).squareRoot()
        let widest = max(spread ?? radius, radius)
        spread = widest
        guard widest - radius >= max(12, widest * 0.22) else { return false }
        finished = true
        return true
    }
}
