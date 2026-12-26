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

To run the test suite, first ensure you have built the project with tests enabled (which is the default). Then, navigate to the `build` directory and execute `ctest`:

```bash
cd build
ctest --verbose
```

#### Test Data and Advanced Configuration

Tests use `tests/data` in the logAnalyzer source tree, including when a parent
project uses `add_subdirectory` or `FetchContent`. To use a different fixture
directory, set `LOGANALYZER_TEST_DATA_DIR` during configuration.

```bash
cmake -B build -S . -DLOGANALYZER_TEST_DATA_DIR=/path/to/your/test/data
```

Additionally, tests are configured to support various build options. For instance, if you've configured your build with sanitizers (like AddressSanitizer or UndefinedBehaviorSanitizer) or coverage enabled, these will automatically apply to the test executables, helping to ensure code quality and correctness. Refer to the main `CMakeLists.txt` and `cmake/compiler_settings.cmake` for details on enabling these features.



### Code Formatting and Quality

Standalone builds look for `clang-format` and provide a `format` target when
it is available. Embedded builds leave formatting to the parent project.

After configuring the project, you can run the formatter with:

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
