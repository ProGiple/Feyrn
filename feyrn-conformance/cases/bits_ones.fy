// test {"ref": "§29 Bits", "out": "11111010\n"}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Bits.onesComplement <- -5, 8;
    }
}
