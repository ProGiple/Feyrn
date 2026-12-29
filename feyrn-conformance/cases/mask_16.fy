// test {"ref": "FY-039", "out": "65535\n", "probe": false}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Bits.mask <- 16;
    }
}
