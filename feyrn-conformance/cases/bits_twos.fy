// test {"ref": "§29 Bits", "out": "11111011\n"}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Bits.twosComplement <- -5, 8;
    }
}
