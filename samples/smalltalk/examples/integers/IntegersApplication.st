IntegersApplication := Object [

    | checks failure |

    expect: actual equals: expected [
        checks := checks + 1.
        (failure = 0 and: [(actual = expected) not]) ifTrue: [failure := checks].
        ^self
    ]

    fib: n [
        n < 2 ifTrue: [^n].
        ^(self fib: n - 1) + (self fib: n - 2)
    ]

    sumTo: limit [
        | sum index |
        sum := 0.
        index := 0.
        [index < limit] whileTrue: [
            sum := sum + ((index bitXor: 85) bitAnd: 255).
            index := index + 1
        ].
        ^sum
    ]

    countDownFrom: start [
        | index steps |
        index := start.
        steps := 0.
        [index >= 0] whileTrue: [
            index := index - 3.
            steps := steps + 1
        ].
        ^steps
    ]

    run [
        | max min |
        checks := 0.
        failure := 0.
        max := SmallInteger maxVal.
        min := SmallInteger minVal.
        self expect: 3 + 4 equals: 7.
        self expect: -5 + 3 equals: -2.
        self expect: 3 - 10 equals: -7.
        self expect: (max + 1) - 1 equals: max.
        self expect: max + 1 > max equals: true.
        self expect: (min - 1) + 1 equals: min.
        self expect: min - 1 < min equals: true.
        self expect: max - -1 > max equals: true.
        self expect: min + -1 < min equals: true.
        self expect: 3 < 4 equals: true.
        self expect: 4 < 3 equals: false.
        self expect: -7 < 2 equals: true.
        self expect: 2 <= 2 equals: true.
        self expect: 3 <= 2 equals: false.
        self expect: 5 > -5 equals: true.
        self expect: 5 >= 6 equals: false.
        self expect: -6 >= -6 equals: true.
        self expect: 3 = 3 equals: true.
        self expect: 3 = 4 equals: false.
        self expect: 1 = nil equals: false.
        self expect: 3 = $a equals: false.
        self expect: 3 ~= 4 equals: true.
        self expect: 3 ~= 3 equals: false.
        self expect: 1 ~= nil equals: true.
        self expect: (2 + max) - max equals: 2.
        self expect: (-6 bitAnd: 3) equals: 2.
        self expect: (-6 bitOr: 3) equals: -5.
        self expect: (-6 bitXor: 3) equals: -7.
        self expect: (12 bitXor: 10) equals: 6.
        self expect: (min bitAnd: -1) equals: min.
        self expect: (max bitXor: -1) equals: min.
        self expect: (self fib: 24) equals: 46368.
        self expect: (self sumTo: 300000) equals: 38248464.
        self expect: (self countDownFrom: 300000) equals: 100001.
        failure = 0 ifTrue: [
            Transcript nextPutAll: 'SmallInteger arithmetic and comparisons: PASS'; lf
        ].
        ^failure
    ]
]
