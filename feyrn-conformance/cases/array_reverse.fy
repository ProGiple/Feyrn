// test {"ref": "FY-023", "out": "4321\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        items: int[] = [1,2,3,4];
        sum: int = 0;
        for-reverse n in items {
            sum = sum * 10 + n;
        } Console.log <- sum;
    }
}
