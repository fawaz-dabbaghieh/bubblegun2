# Pinned tool versions. Change a revision here and the tool is rebuilt and its runs are repeated.
BG2_REPO=${BG2_REPO:-https://github.com/fawaz-dabbaghieh/bubblegun2}
BG2_REF=${BG2_REF:-dev}                                     # a branch, tag or commit
BUBBLEGUN_REPO=https://github.com/fawaz-dabbaghieh/bubble_gun
BUBBLEGUN_REF=8394d044813074755dd90f5102782d4254f2a0fe      # v1.2.0
BF_REPO=https://github.com/algbio/BubbleFinder
BF_REF=91c34767f0ec2c263d735fe4734ce443cf3ec5b9             # 1.1.0 + fixes, 2026-12-18
BF_NATIVE=${BF_NATIVE:-ON}                                  # -march=native is BubbleFinder's own default
BILLI_REPO=https://github.com/at-cg/billi
BILLI_REF=c45783e79c282a4a99f6b228af89cb53731c4eb5          # 1.2 + fixes, 2026-11-25
GFATOOLS_REPO=https://github.com/lh3/gfatools
GFATOOLS_REF=39c54d5dfe4678d4cfb75b37bd27d4fb21f4de72       # 0.5-r296
# vg comes from bioconda, see environment.yml
