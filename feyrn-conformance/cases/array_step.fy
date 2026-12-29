// test {"ref": "FY-024", "out": "13\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        items: int[] = [1,2,3,4];
        sum: int = 0;
        for n in items step 2 {
            sum = sum * 10 + n;
        } Console.log <- sum;
    }
}
