// test {"ref": "FY-009", "modes": ["check"], "warning": "Condition is always false", "probe": true}
class Probe {
    inspect {
        -arg x: int;
        if x > 0xA {
            if x < 0x5 {
                Console.log <- x;
            }
        }
    }
    main {
        Console.log <- 1;
    }
}
