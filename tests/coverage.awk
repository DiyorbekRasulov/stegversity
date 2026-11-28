# tidies up what gcov -n prints into one line per file
#
# gcov prints pairs of lines like
#   File '../../src/image.c'
#   Lines executed:85.00% of 120
# and then one last Lines executed line with no File line in front
# of it, which is the total across every file

/^File/ {
    file = $2
}

/^Lines executed/ {
    if (file == "") {
        print "\ntotal " $0
    } else {
        print file "  " $0
    }

    file = ""
}
