struct GroupingGenerationStep {};

struct SuspendedGroupingLayout {
	Expression *root{};
	std::vector<Expression *> expressions;
	std::vector<size_t> argumentOffsets;
	std::vector<Expression *> arguments;
	std::vector<bool> explicitGroups;
};

// Candidate validation may temporarily apply another grouping to the same
// expression nodes. Keep exactly the currently suspended pointer layout so the
// generator can resume deterministically without retaining earlier candidates.
static SuspendedGroupingLayout captureSuspendedGroupingLayout(Expression *root, const ExpressionNodeSet &expressionNodes) {
	SuspendedGroupingLayout layout;
	layout.root = root;
	layout.expressions.reserve(expressionNodes.size());
	layout.argumentOffsets.reserve(expressionNodes.size() + 1);
	layout.explicitGroups.reserve(expressionNodes.size());
	size_t argumentCount = 0;
	for (Expression *expression : expressionNodes)
		argumentCount += unconvertedExpression(expression)->arguments.size();
	layout.arguments.reserve(argumentCount);
	for (Expression *expression : expressionNodes) {
		layout.expressions.push_back(expression);
		layout.argumentOffsets.push_back(layout.arguments.size());
		layout.arguments.insert(
			layout.arguments.end(), unconvertedExpression(expression)->arguments.begin(),
			unconvertedExpression(expression)->arguments.end()
		);
		layout.explicitGroups.push_back(unconvertedExpression(expression)->isExplicitGroup);
	}
	layout.argumentOffsets.push_back(layout.arguments.size());
	return layout;
}

static void applySuspendedGroupingLayout(const SuspendedGroupingLayout &layout) {
	for (size_t expressionIndex = 0; expressionIndex < layout.expressions.size(); expressionIndex++) {
		Expression *expression = layout.expressions[expressionIndex];
		auto argumentsBegin = layout.arguments.begin() + layout.argumentOffsets[expressionIndex];
		auto argumentsEnd = layout.arguments.begin() + layout.argumentOffsets[expressionIndex + 1];
		unconvertedExpression(expression)->arguments.assign(argumentsBegin, argumentsEnd);
		unconvertedExpression(expression)->isExplicitGroup = layout.explicitGroups[expressionIndex];
	}
}

struct GroupingCandidate {
	Expression *root{};
	const std::unordered_set<Expression *> *fixedGroupingRoots{};
	const SuspendedGroupingLayout *suspendedGrouping{};
};

struct GroupingGenerationState {
	InferenceContext &context;
	const BindingFrameStack &flexBindingFrameStack;
	std::unordered_set<Expression *> fixedGroupingRoots;
	ExpressionNodeSet originalExpressionNodes;
	std::vector<Expression *> flatNodes;
	ExpressionNodeSet opaqueNodes;
};

static bool isOpaqueGroupingNode(Expression *expression, bool isOnBoundary, bool isRoot, bool forceLocal) {
	return !isRoot && (forceLocal || unconvertedExpression(expression)->isExplicitGroup || !isOnBoundary);
}

// Keep suspended enumeration state out of recursive inference's native stack.
[[gnu::noinline]] static GroupingGenerator<GroupingCandidate> generateExpressionGroupingCandidates(
	Expression *&expr, InferenceContext &context, bool alreadyOrdered, const BindingFrameStack &flexBindingFrameStack
);

static GroupingGenerator<GroupingGenerationStep> generatePrioritizedGroupingChoices(
	Expression *&current, bool isOnBoundary, bool isRoot, bool forceLocal, bool includeBoundaryArguments,
	GroupingGenerationState &state
);

static GroupingGenerator<GroupingGenerationStep>
generateOpaqueGroupingChoices(Expression *&current, GroupingGenerationState &state) {
	if (state.fixedGroupingRoots.contains(current)) {
		co_yield GroupingGenerationStep{};
		co_return;
	}

	Expression *savedCurrent = current;
	bool preserveExplicitGroup = current && unconvertedExpression(current)->isExplicitGroup;
	GroupingSnapshot savedCurrentSnapshot = captureGroupingSnapshot(savedCurrent);
	Expression *groupedCurrent = current;
	auto childCandidates =
		generateExpressionGroupingCandidates(groupedCurrent, state.context, false, state.flexBindingFrameStack);
	while (childCandidates.next()) {
		const GroupingCandidate &childCandidate = childCandidates.current();
		Expression *groupedExpression = childCandidate.root;
		if (preserveExplicitGroup && groupedExpression)
			unconvertedExpression(groupedExpression)->isExplicitGroup = true;
		current = groupedExpression;

		std::vector<Expression *> insertedRoots;
		insertedRoots.reserve(childCandidate.fixedGroupingRoots->size());
		for (Expression *root : *childCandidate.fixedGroupingRoots) {
			if (state.fixedGroupingRoots.insert(root).second)
				insertedRoots.push_back(root);
		}

		auto choices = generatePrioritizedGroupingChoices(current, true, true, false, true, state);
		while (choices.next())
			co_yield GroupingGenerationStep{};

		for (Expression *root : insertedRoots)
			state.fixedGroupingRoots.erase(root);
		applyGroupingSnapshot(savedCurrentSnapshot);
		if (preserveExplicitGroup && savedCurrent)
			unconvertedExpression(savedCurrent)->isExplicitGroup = true;
		groupedCurrent = savedCurrent;
		current = savedCurrent;
	}
	current = savedCurrent;
}

static GroupingGenerator<GroupingGenerationStep> generatePrioritizedGroupingArgumentChoices(
	Expression *parentExpression, bool hasLeftEdge, bool hasRightEdge, bool includeBoundaryArguments, int sourceArgumentIndex,
	GroupingGenerationState &state
) {
	if (sourceArgumentIndex < 0) {
		co_yield GroupingGenerationStep{};
		co_return;
	}

	bool isLeftBoundaryArgument = hasLeftEdge && sourceArgumentIndex == 0;
	bool isRightBoundaryArgument =
		hasRightEdge && sourceArgumentIndex + 1 == static_cast<int>(unconvertedExpression(parentExpression)->arguments.size());
	if (!includeBoundaryArguments && (isLeftBoundaryArgument || isRightBoundaryArgument)) {
		auto remainingChoices = generatePrioritizedGroupingArgumentChoices(
			parentExpression, hasLeftEdge, hasRightEdge, includeBoundaryArguments, sourceArgumentIndex - 1, state
		);
		while (remainingChoices.next())
			co_yield GroupingGenerationStep{};
		co_return;
	}

	Expression *savedArgument = unconvertedExpression(parentExpression)->arguments[sourceArgumentIndex];
	Expression *argumentExpression = savedArgument;
	bool forceLocalArgument = argumentHasAdjacentSiblingSlot(parentExpression, sourceArgumentIndex);
	auto argumentChoices = generatePrioritizedGroupingChoices(
		argumentExpression, isLeftBoundaryArgument || isRightBoundaryArgument, false, forceLocalArgument, true, state
	);
	while (argumentChoices.next()) {
		unconvertedExpression(parentExpression)->arguments[sourceArgumentIndex] = argumentExpression;
		auto remainingChoices = generatePrioritizedGroupingArgumentChoices(
			parentExpression, hasLeftEdge, hasRightEdge, includeBoundaryArguments, sourceArgumentIndex - 1, state
		);
		while (remainingChoices.next())
			co_yield GroupingGenerationStep{};
	}
	unconvertedExpression(parentExpression)->arguments[sourceArgumentIndex] = savedArgument;
}

static GroupingGenerator<GroupingGenerationStep> generatePrioritizedGroupingChoices(
	Expression *&current, bool isOnBoundary, bool isRoot, bool forceLocal, bool includeBoundaryArguments,
	GroupingGenerationState &state
) {
	if (!expressionHasGroupingShape(current)) {
		co_yield GroupingGenerationStep{};
		co_return;
	}

	if (isOpaqueGroupingNode(current, isOnBoundary, isRoot, forceLocal)) {
		auto opaqueChoices = generateOpaqueGroupingChoices(current, state);
		while (opaqueChoices.next())
			co_yield GroupingGenerationStep{};
		co_return;
	}

	Expression *parentExpression = current;
	bool hasLeftEdge = startsWithArgument(parentExpression);
	bool hasRightEdge = endsWithArgument(parentExpression);
	auto argumentChoices = generatePrioritizedGroupingArgumentChoices(
		parentExpression, hasLeftEdge, hasRightEdge, includeBoundaryArguments,
		static_cast<int>(unconvertedExpression(parentExpression)->arguments.size()) - 1, state
	);
	while (argumentChoices.next())
		co_yield GroupingGenerationStep{};
}

static GroupingGenerator<GroupingGenerationStep>
generateCompletedGroupingChoices(Expression *&candidateRoot, GroupingGenerationState &state) {
	bool inserted = expressionHasGroupingShape(candidateRoot) && state.fixedGroupingRoots.insert(candidateRoot).second;
	auto choices = generatePrioritizedGroupingChoices(candidateRoot, true, true, false, true, state);
	while (choices.next())
		co_yield GroupingGenerationStep{};
	if (inserted)
		state.fixedGroupingRoots.erase(candidateRoot);
}

static bool
canClaimGroupingSpan(int start, int end, int rootIndex, Expression *rootExpression, const GroupingGenerationState &state) {
	if (!expressionHasGroupingShape(rootExpression) || state.opaqueNodes.contains(rootExpression))
		return false;
	bool hasLeftEdge = startsWithArgument(rootExpression);
	bool hasRightEdge = endsWithArgument(rootExpression);
	if (hasLeftEdge && rootIndex == start)
		return false;
	if (hasRightEdge && rootIndex == end)
		return false;
	if (!hasLeftEdge && rootIndex > start)
		return false;
	if (!hasRightEdge && rootIndex < end)
		return false;
	return true;
}

static bool
isEligibleGroupingRoot(int start, int end, int rootIndex, Expression *rootExpression, GroupingGenerationState &state) {
	if (!canClaimGroupingSpan(start, end, rootIndex, rootExpression, state))
		return false;
	for (int otherIndex = start; otherIndex <= end; otherIndex++) {
		if (otherIndex == rootIndex)
			continue;
		Expression *otherExpression = state.flatNodes[otherIndex];
		if (!canClaimGroupingSpan(start, end, otherIndex, otherExpression, state))
			continue;
		if (expressionMustEvaluateBefore(rootExpression, otherExpression))
			return false;
	}
	return true;
}

struct GroupingParentOperand {
	Expression *parent;
	bool left;
};

static bool isBinaryInfixGroupingOperator(Expression *expression) {
	return startsWithArgument(expression) && endsWithArgument(expression) &&
		   unconvertedExpression(expression)->arguments.size() == 2;
}

static bool permitsGroupingOperand(const std::optional<GroupingParentOperand> &parentOperand, Expression *operand) {
	if (!parentOperand || !isBinaryInfixGroupingOperator(parentOperand->parent) || !isBinaryInfixGroupingOperator(operand))
		return true;
	const PatternFamily *family = expressionPrecedenceFamily(parentOperand->parent);
	if (!family || family != expressionPrecedenceFamily(operand))
		return true;
	switch (family->associativity) {
	case PatternAssociativity::Left:
		return parentOperand->left;
	case PatternAssociativity::Right:
		return !parentOperand->left;
	case PatternAssociativity::Unspecified:
		return true;
	}
	crashCompilerBug("unknown pattern associativity");
}

static bool groupingSpanHasEligibleRoot(
	int start, int end, GroupingGenerationState &state, const GroupingParentOperand &parentOperand
) {
	if (start > end)
		return false;
	if (start == end) {
		Expression *operand = state.flatNodes[start];
		return state.opaqueNodes.contains(operand) || permitsGroupingOperand(parentOperand, operand);
	}
	for (int rootIndex = end; rootIndex >= start; rootIndex--) {
		Expression *operand = state.flatNodes[rootIndex];
		if (permitsGroupingOperand(parentOperand, operand) &&
			isEligibleGroupingRoot(start, end, rootIndex, operand, state))
			return true;
	}
	return false;
}

static GroupingGenerator<Expression *> generateFlatExpressionGroupings(
	int start, int end, GroupingGenerationState &state, std::optional<GroupingParentOperand> parentOperand = std::nullopt
);

static GroupingGenerator<Expression *> generateRightExpressionGroupings(
	Expression *rootExpression, int rootIndex, int end, bool hasRightEdge, Expression *savedRight,
	GroupingGenerationState &state
) {
	if (!hasRightEdge) {
		Expression *candidateRoot = rootExpression;
		auto choices = generatePrioritizedGroupingChoices(candidateRoot, true, true, false, true, state);
		while (choices.next())
			co_yield rootExpression;
		co_return;
	}

	auto rightGroupings =
		generateFlatExpressionGroupings(rootIndex + 1, end, state, GroupingParentOperand{rootExpression, false});
	while (rightGroupings.next()) {
		Expression *rightResult = rightGroupings.current();
		if (expressionContains(rightResult, rootExpression))
			continue;
		unconvertedExpression(rootExpression)->arguments.back() = rightResult;
		Expression *candidateRoot = rootExpression;
		auto choices = generatePrioritizedGroupingChoices(candidateRoot, true, true, false, true, state);
		while (choices.next())
			co_yield rootExpression;
	}
	unconvertedExpression(rootExpression)->arguments.back() = savedRight;
}

static GroupingGenerator<Expression *> generateFlatExpressionGroupings(
	int start, int end, GroupingGenerationState &state, std::optional<GroupingParentOperand> parentOperand
) {
	if (start > end)
		co_return;
	if (start == end) {
		Expression *singleExpression = state.flatNodes[start];
		if (state.opaqueNodes.contains(singleExpression)) {
			auto opaqueChoices = generateOpaqueGroupingChoices(singleExpression, state);
			while (opaqueChoices.next()) {
				auto completedChoices = generateCompletedGroupingChoices(singleExpression, state);
				// The entire authored operand is opaque to this parent.
				// Its internal chain was grouped at its own boundary.
				while (completedChoices.next())
					co_yield singleExpression;
			}
			co_return;
		}
		auto completedChoices = generateCompletedGroupingChoices(singleExpression, state);
		while (completedChoices.next())
			if (permitsGroupingOperand(parentOperand, singleExpression))
				co_yield singleExpression;
		co_return;
	}

	for (int rootIndex = end; rootIndex >= start; rootIndex--) {
		Expression *rootExpression = state.flatNodes[rootIndex];
		if (!isEligibleGroupingRoot(start, end, rootIndex, rootExpression, state) ||
			!permitsGroupingOperand(parentOperand, rootExpression))
			continue;

		bool hasLeftEdge = startsWithArgument(rootExpression);
		bool hasRightEdge = endsWithArgument(rootExpression);
		// Reject an impossible operand before enumerating any of its sibling's
		// groupings. Otherwise an associative chain repeatedly rebuilds its
		// entire valid side before discovering that the other side is forbidden.
		if ((hasRightEdge && !groupingSpanHasEligibleRoot(
				rootIndex + 1, end, state, GroupingParentOperand{rootExpression, false}
			)) ||
			(hasLeftEdge && !groupingSpanHasEligibleRoot(
				start, rootIndex - 1, state, GroupingParentOperand{rootExpression, true}
			)))
			continue;
		const auto &arguments = unconvertedExpression(rootExpression)->arguments;
		Expression *savedLeft = hasLeftEdge ? arguments.front() : nullptr;
		Expression *savedRight = hasRightEdge ? arguments.back() : nullptr;
		bool inserted = state.fixedGroupingRoots.insert(rootExpression).second;

		if (hasLeftEdge) {
			auto leftGroupings =
				generateFlatExpressionGroupings(start, rootIndex - 1, state, GroupingParentOperand{rootExpression, true});
			while (leftGroupings.next()) {
				Expression *leftResult = leftGroupings.current();
				if (expressionContains(leftResult, rootExpression))
					continue;
				unconvertedExpression(rootExpression)->arguments.front() = leftResult;
				auto rightGroupings =
					generateRightExpressionGroupings(rootExpression, rootIndex, end, hasRightEdge, savedRight, state);
				while (rightGroupings.next())
					co_yield rightGroupings.current();
				unconvertedExpression(rootExpression)->arguments.front() = savedLeft;
			}
		} else {
			auto rightGroupings =
				generateRightExpressionGroupings(rootExpression, rootIndex, end, hasRightEdge, savedRight, state);
			while (rightGroupings.next())
				co_yield rightGroupings.current();
		}

		if (hasLeftEdge)
			unconvertedExpression(rootExpression)->arguments.front() = savedLeft;
		if (hasRightEdge)
			unconvertedExpression(rootExpression)->arguments.back() = savedRight;
		if (inserted)
			state.fixedGroupingRoots.erase(rootExpression);
	}
}

static void collectFlatGroupingNodes(Expression *expr, GroupingGenerationState &state) {
	struct CollectionFrame {
		Expression *expression;
		bool isOnBoundary;
		bool isRoot;
		bool emitOperator;
	};

	std::stack<CollectionFrame> pending;
	pending.push({expr, true, true, false});
	while (!pending.empty()) {
		CollectionFrame frame = pending.top();
		pending.pop();
		Expression *expression = frame.expression;
		if (frame.emitOperator) {
			state.flatNodes.push_back(expression);
			continue;
		}
		if (!expressionHasGroupingShape(expression)) {
			state.flatNodes.push_back(expression);
			continue;
		}
		if (isOpaqueGroupingNode(expression, frame.isOnBoundary, frame.isRoot, false)) {
			state.opaqueNodes.insert(expression);
			state.flatNodes.push_back(expression);
			continue;
		}

		bool hasLeftEdge = startsWithArgument(expression);
		bool hasRightEdge = endsWithArgument(expression);
		const auto &arguments = unconvertedExpression(expression)->arguments;
		if (hasRightEdge)
			pending.push({arguments.back(), true, false, false});
		pending.push({expression, frame.isOnBoundary, frame.isRoot, true});
		if (hasLeftEdge)
			pending.push({arguments.front(), true, false, false});
	}
}

static size_t ambiguousGroupingOperatorCount(const GroupingGenerationState &state) {
	ExpressionNodeSet ambiguous;
	for (size_t i = 0; i < state.flatNodes.size(); i++) {
		Expression *left = state.flatNodes[i];
		if (!expressionHasGroupingShape(left) || state.opaqueNodes.contains(left))
			continue;
		for (size_t j = i + 1; j < state.flatNodes.size(); j++) {
			Expression *right = state.flatNodes[j];
			if (!expressionHasGroupingShape(right) || state.opaqueNodes.contains(right))
				continue;
			const PatternFamily *family = expressionPrecedenceFamily(left);
			if (expressionMustEvaluateBefore(left, right) || expressionMustEvaluateBefore(right, left) ||
				(family && family == expressionPrecedenceFamily(right) && isBinaryInfixGroupingOperator(left) &&
				 isBinaryInfixGroupingOperator(right) && family->associativity != PatternAssociativity::Unspecified))
				continue;
			bool leftInfix = startsWithArgument(left) && endsWithArgument(left);
			bool rightInfix = startsWithArgument(right) && endsWithArgument(right);
			// A prefix/suffix boundary is one unresolved capture, regardless
			// of how many associated infix operators it can enclose.
			if (leftInfix == rightInfix || !leftInfix)
				ambiguous.insert(left);
			if (leftInfix == rightInfix || !rightInfix)
				ambiguous.insert(right);
		}
	}
	return ambiguous.size();
}

static GroupingGenerator<GroupingCandidate> generateExpressionGroupingCandidates(
	Expression *&expr, InferenceContext &context, bool alreadyOrdered, const BindingFrameStack &flexBindingFrameStack
) {
	GroupingGenerationState state{context, flexBindingFrameStack, {}, {}, {}, {}};
	if (collectGroupingNodes(expr, state.originalExpressionNodes)) {
		if (!context.hasTypeFailureDiagnostic)
			context.fail(
				buildFailureDetailDiagnostic(
					captureDiagnosticExpressionSnapshot(expr).range, "internal operand regrouping cycle detected"
				),
				1
			);
		co_return;
	}

	recomputeRanges(expr);
	if (alreadyOrdered) {
		bool inserted = expressionHasGroupingShape(expr) && state.fixedGroupingRoots.insert(expr).second;
		SuspendedGroupingLayout suspendedGrouping = captureSuspendedGroupingLayout(expr, state.originalExpressionNodes);
		co_yield GroupingCandidate{expr, &state.fixedGroupingRoots, &suspendedGrouping};
		applySuspendedGroupingLayout(suspendedGrouping);
		expr = suspendedGrouping.root;
		if (inserted)
			state.fixedGroupingRoots.erase(expr);
		co_return;
	}

	collectFlatGroupingNodes(expr, state);
	if (ambiguousGroupingOperatorCount(state) > 8) {
		if (!context.hasTypeFailureDiagnostic)
			context.fail(
				buildFailureDetailDiagnostic(
					captureDiagnosticExpressionSnapshot(expr).range, "too many ambiguous operand groupings"
				),
				1
			);
		co_return;
	}

	auto groupings = generateFlatExpressionGroupings(0, static_cast<int>(state.flatNodes.size()) - 1, state);
	while (groupings.next()) {
		Expression *candidateRoot = groupings.current();
		expr = candidateRoot;
		ExpressionNodeSet candidateExpressionNodes;
		bool candidateHasCycle = collectGroupingNodes(expr, candidateExpressionNodes);
		requireCompilerInvariant(
			!candidateHasCycle && expressionNodeSetsEqual(candidateExpressionNodes, state.originalExpressionNodes),
			"operand regrouping changed the expression node set"
		);
		recomputeRanges(expr);
		bool inserted = expressionHasGroupingShape(expr) && state.fixedGroupingRoots.insert(expr).second;
		SuspendedGroupingLayout suspendedGrouping = captureSuspendedGroupingLayout(expr, state.originalExpressionNodes);
		co_yield GroupingCandidate{expr, &state.fixedGroupingRoots, &suspendedGrouping};
		applySuspendedGroupingLayout(suspendedGrouping);
		expr = suspendedGrouping.root;
		if (inserted)
			state.fixedGroupingRoots.erase(candidateRoot);
	}
}

static GroupingEnumerationProgress enumerateExpressionGroupings(
	Expression *&expr, InferenceContext &context, bool alreadyOrdered, const BindingFrameStack &flexBindingFrameStack,
	const std::function<GroupingEnumerationProgress(Expression *&, const std::unordered_set<Expression *> &)> &onCandidate
) {
	GroupingEnumerationProgress result = GroupingEnumerationProgress::NoCandidate;
	auto candidates = generateExpressionGroupingCandidates(expr, context, alreadyOrdered, flexBindingFrameStack);
	while (candidates.next()) {
		const GroupingCandidate &candidate = candidates.current();
		expr = candidate.root;
		GroupingEnumerationProgress progress = onCandidate(expr, *candidate.fixedGroupingRoots);
		result = mergeGroupingEnumerationProgress(result, progress);
		if (progress == GroupingEnumerationProgress::Stop)
			return GroupingEnumerationProgress::Stop;
		applySuspendedGroupingLayout(*candidate.suspendedGrouping);
		expr = candidate.suspendedGrouping->root;
		recomputeRanges(expr);
	}
	return result;
}
