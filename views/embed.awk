# 每行 <!-- name --> 开始一个 HTML 片段。仅转义 C 字面量，保留编译器的 printf 检查。
/^<!-- [a-z_]+ -->$/ {
    if (name) print "\"\""
    name = $2
    if (seen[name]++) { print "重复模板: " name > "/dev/stderr"; exit 1 }
    print "#define VIEW_" name " \\"
    next
}
NF {
    gsub(/\\/, "\\\\\\\\")
    gsub(/"/, "\\\"")
    print "\"" $0 "\\n\" \\"
}
END { print "\"\"" }
