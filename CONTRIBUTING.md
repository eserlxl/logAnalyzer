# Contributing to logAnalyzer

First off, thank you for considering contributing to logAnalyzer! It's people like you that make logAnalyzer such a great tool.

## Where do I go from here?

If you've noticed a bug or have a feature request, [make one](https://github.com/eserlxl/logAnalyzer/issues/new)! It's generally best if you get confirmation of your bug or approval for your feature request this way before starting to code.

### Fork & create a branch

If this is something you think you can fix, then [fork logAnalyzer](https://github.com/eserlxl/logAnalyzer/fork) and create a branch with a descriptive name.

A good branch name would be (where issue #123 is the ticket you're working on):

```sh
git checkout -b 123-add-a-new-feature
```

### Running the Test Suite

Run these commands from the repository root. Explicitly enable testing to
override a cached `BUILD_TESTING=OFF`. An empty test selection fails the run.

```bash
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build -j4
ctest --test-dir build -j4 --no-tests=error --output-on-failure
```

Add `--verbose` to see output from passing tests. See the [build guide](docs/build.md#running-tests)
for running a subset or using a multi-configuration generator.

Compiler warnings do not stop the build. With CMake 3.24 or newer, `-DCMAKE_COMPILE_WARNING_AS_ERROR=ON`
on the first command makes them errors, as in the CI.

#### Test Data and Advanced Configuration

Tests use `tests/data` in the logAnalyzer source tree, including when a parent
project uses `add_subdirectory` or `FetchContent`. To use a different fixture
directory, set `LOGANALYZER_TEST_DATA_DIR` during configuration.

```bash
cmake -S . -B build -DBUILD_TESTING=ON -DLOGANALYZER_TEST_DATA_DIR=/path/to/your/test/data
```

Rebuild the tests after changing the directory. The [sanitizer and coverage options](docs/build.md#build-options)
also apply to tests. Test targets use C++23 by default (`LOGANALYZER_TEST_CXX_STANDARD=23`).

### Code Formatting and Quality

Format only the lines that you change. `git clang-format` comes with `clang-format`
and does this for staged changes:

```bash
git add -u
git clang-format
```

It leaves its own edits unstaged, so you can look at them before you add them.

Standalone builds look for `clang-format` and provide a `format` target when
it is available. Embedded builds leave formatting to the parent project.

The target formats `src/*.cpp` and `include/*.h` recursively in place, including
lines that your work does not touch. It skips the tests.

```bash
cmake --build build --target format
```

### Implement your fix or feature

At this point, you're ready to make your changes! Feel free to ask for help; everyone is a beginner at first :smile_cat:

### Make a Pull Request

At this point, you should switch back to your main branch and make sure it's up to date with logAnalyzer's main branch.

```sh
git remote add upstream git@github.com:eserlxl/logAnalyzer.git
git checkout main
git pull upstream main
```

Then update your feature branch from your local copy of main, and push it!

```sh
git checkout 123-add-a-new-feature
git rebase main
git push --force-with-lease origin 123-add-a-new-feature
```

Finally, go to GitHub and [make a Pull Request](https://github.com/eserlxl/logAnalyzer/compare)

### Keeping your Pull Request updated

If a maintainer asks you to "rebase" your PR, they're saying that a lot of code has changed, and that you need to update your branch so it's easier to merge.

To learn more about rebasing and merging, check out this guide on [merging vs. rebasing](https://www.atlassian.com/git/tutorials/merging-vs-rebasing).

Once you've rebased your branch, you'll have to force push to update the PR.

```sh
git push --force-with-lease origin 123-add-a-new-feature
```
