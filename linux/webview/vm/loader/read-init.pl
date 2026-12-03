# Linux 依序展開多個 newc；取最後一次出現的開機程式與候選 ELF 指紋。
# cpio 工具預設停在第一個 TRAILER!!!。只讀取指定檔名，不展開封裝內的路徑。
use strict;
use warnings;
use Digest::SHA qw(sha256_hex);
my ($init, $digest, $revision) = @ARGV;
binmode STDIN;
sub take_bytes {
    my ($size) = @_;
    my $data = '';
    while (length($data) < $size) {
        read(STDIN, $data, $size - length($data), length($data)) or die "incomplete newc\n";
    }
    return $data;
}
while (read(STDIN, my $first, 1)) {
    next if $first eq "\0";
    my $header = $first . take_bytes(109);
    $header =~ /\A070701([0-9a-fA-F]{104})\z/ or die "unknown initramfs\n";
    my @fields = map { hex($_) } ($1 =~ /(.{8})/g);
    my ($size, $namesize) = @fields[6,11];
    $namesize > 0 && $namesize <= 4096 or die "invalid newc path\n";
    my $name = take_bytes($namesize);
    chop($name) eq "\0" or die "invalid newc name\n";
    $name =~ s!^\./!!;
    take_bytes((4 - (110 + $namesize) % 4) % 4);
    if ($name eq 'init' || $name eq 'agenticos-web-loader/ld.so' || ($revision && $name eq 'agenticos-web-loader/revision')) {
        $size <= 1048576 && ($fields[1] & 0170000) == 0100000 or die "unexpected initramfs entry\n";
        my $data = take_bytes($size);
        my $loader = $name eq 'agenticos-web-loader/ld.so';
        my $output = $loader ? $digest : $name eq 'init' ? $init : $revision;
        open(my $file, '>', $output) or die "$!\n";
        print {$file} $loader ? sha256_hex($data)."\n" : $data;
        close($file) or die "$!\n";
    } else {
        for (my $left=$size; $left>0; $left-=65536) { take_bytes($left>65536 ? 65536 : $left); }
    }
    take_bytes((4 - $size % 4) % 4);
}
-f $init or die "missing init\n";
