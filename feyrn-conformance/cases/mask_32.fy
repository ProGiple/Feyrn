// test {"ref": "FY-039", "out": "4294967295\n", "probe": true}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Bits.mask <- 32;
    }
}
