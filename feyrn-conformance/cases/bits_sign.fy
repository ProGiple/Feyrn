// test {"ref": "§29 Bits", "out": "10000101\n"}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Bits.signMagnitude <- -5, 8;
    }
}
