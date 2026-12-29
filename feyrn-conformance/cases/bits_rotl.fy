// test {"ref": "§29 Bits", "out": "3\n"}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Bits.rotl <- 129, 1, 8;
    }
}
