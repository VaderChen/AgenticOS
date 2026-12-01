# 將溫度、百分比與時間轉為台灣華語讀法。
BEGIN {
    number = "([+]|-|−)?[0-9]+([.][0-9]+)?"
    separator = "[[:blank:]]*(～|〜|–|—|~|-)[[:blank:]]*"
    unit = "(°[[:blank:]]*[CFcf]|℃|℉|%|％)"
    quantity = number "(" separator number ")?[[:blank:]]*" unit
    clock = "([01]?[0-9]|2[0-3]):[0-5][0-9]"
    token = "(" quantity ")|(" clock ")"
}
function spoken_number(s) {
    sub(/^(-|−)/, "負", s)
    sub(/^[+]/, "正", s)
    return s
}
function measurement(s,    first, rest, reading, prefix, suffix) {
    if (s ~ /(%|％)$/) prefix = "百分之"
    else {
        prefix = (s ~ /([Ff]|℉)$/ ? "華氏" : "攝氏")
        suffix = "度"
    }
    sub("[[:blank:]]*" unit "$", "", s)
    match(s, "^" number)
    first = substr(s, 1, RLENGTH)
    rest = substr(s, RLENGTH + 1)
    reading = prefix spoken_number(first)
    if (length(rest)) {
        sub("^" separator, "", rest)
        reading = reading "到" (suffix ? "" : prefix) spoken_number(rest)
    }
    return reading suffix
}
{
    text = $0
    gsub(/\*\*/, "", text)
    chinese = ""
    while (match(text, token)) {
        part = substr(text, RSTART, RLENGTH)
        chinese = chinese substr(text, 1, RSTART - 1)
        text = substr(text, RSTART + RLENGTH)
        if (part ~ /:/) {
            split(part, time_parts, ":")
            chinese = chinese (time_parts[1] + 0) "點" (time_parts[2] + 0) "分"
        } else chinese = chinese measurement(part)
    }
    print chinese text
}
