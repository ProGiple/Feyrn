// test {"ref": "§29 Bits", "out": "00001100\n"}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Bits.toBin <- 12, 8;
    }
}
