// test {"ref": "§29 Bits", "out": "129\n"}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Bits.rotr <- 3, 1, 8;
    }
}
