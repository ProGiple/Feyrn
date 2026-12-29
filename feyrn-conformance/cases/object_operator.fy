// test {"ref": "§6", "out": "12\n", "modes": ["vm", "fbc"]}
frame Vec {
    field x: int = 0;
    operator+ (Vec) {
        -arg rhs: Vec;
        return new Vec {
            x = this.x + rhs.x
        };
    }
}
class Probe {
    main {
        v = new Vec {
            x = 7
        };
        w = new Vec {
            x = 5
        };
        s = v + w;
        Console.log <- s.x;
    }
}
