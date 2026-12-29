// test {"ref": "§29 Bits", "out": "8\n"}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Bits.toggleBit <- 10, 1;
    }
}
