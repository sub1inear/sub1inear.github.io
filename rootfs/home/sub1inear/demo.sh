# Run me with: sh demo.sh
echo "The kernel log:"
dmesg | tail -n 4
echo
echo "Posts that mention I2C:"
grep -i i2c blog/2025-03-28-making-of-rift-part-1.md | wc
echo "One file among many:"
stat /usr/share/img/ardudemon
bsearch 1000000
