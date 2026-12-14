#include "compileTimeValue.h"
#include "compileTimeFloatingValue.h"
#include "expression.h"
#include "numericLiteral.h"
#include "parseContext.h"
#include "pattern/pattern_tree/patternElement.h"
#include "llvm/ADT/APFloat.h"
#include "llvm/TargetParser/Host.h"
#include "llvm/TargetParser/Triple.h"
#include <cmath>
#include <cstdint>
#include <limits>

bool isCompileTimeKnown(const CompileTimeValue &value) { return !std::holds_alternative<std::monostate>(value); }

std::optional<bool> compileTimeTruthiness(const CompileTimeValue &value) {
	if (auto *boolean = std::get_if<bool>(&value))
		return *boolean;
	if (std::optional<double> number = getCompileTimeNumericValue(value))
		return *number != 0.0;
	if (auto *text = std::get_if<std::string>(&value))
		return !text->empty();
	return std::nullopt;
}

std::optional<std::int64_t> getCompileTimeIntegerValue(const CompileTimeValue &value) {
	if (const auto *integer = std::get_if<WideInteger>(&value)) {
		if (integer->isUnsigned ? integer->bits.getActiveBits() <= 63 : integer->bits.isSignedIntN(64))
			return integer->bits.sextOrTrunc(64).getSExtValue();
		return std::nullopt;
	}
	if (auto *integer = std::get_if<std::int64_t>(&value))
		return *integer;
	if (auto *integer = std::get_if<std::uint64_t>(&value)) {
		if (*integer <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
			return static_cast<std::int64_t>(*integer);
		return std::nullopt;
	}
	auto *number = std::get_if<double>(&value);
	if (!number || !std::isfinite(*number))
		return std::nullopt;
	double truncated = std::trunc(*number);
	if (*number != truncated)
		return std::nullopt;
	constexpr std::uint64_t maxExactMagnitude = std::uint64_t{1} << std::numeric_limits<double>::digits;
	if (truncated < -static_cast<double>(maxExactMagnitude) || truncated > static_cast<double>(maxExactMagnitude))
		return std::nullopt;
	if (truncated < static_cast<double>(std::numeric_limits<std::int64_t>::min()) ||
		truncated > static_cast<double>(std::numeric_limits<std::int64_t>::max())) {
		return std::nullopt;
	}
	return static_cast<std::int64_t>(truncated);
}

std::optional<std::uint64_t> getCompileTimeUnsignedIntegerValue(const CompileTimeValue &value) {
	if (const auto *integer = std::get_if<WideInteger>(&value)) {
		if (integer->bits.isIntN(64) || (!integer->isUnsigned && integer->bits.isSignedIntN(64)))
			return integer->bits.zextOrTrunc(64).getZExtValue();
		return std::nullopt;
	}
	if (auto *integer = std::get_if<std::uint64_t>(&value))
		return *integer;
	if (auto *integer = std::get_if<std::int64_t>(&value))
		return static_cast<std::uint64_t>(*integer);
	if (auto *minimumMagnitude = std::get_if<MinimumSignedIntegerMagnitude>(&value)) {
		requireCompilerInvariant(minimumMagnitude->identity != nullptr, "minimum integer magnitude has no identity");
		return std::uint64_t{1} << 63;
	}
	if (auto *number = std::get_if<double>(&value)) {
		if (!std::isfinite(*number) || *number < 0.0)
			return std::nullopt;
		double truncated = std::trunc(*number);
		if (truncated >= 18446744073709551616.0)
			return std::nullopt;
		return static_cast<std::uint64_t>(truncated);
	}
	return std::nullopt;
}

std::optional<double> getCompileTimeNumericValue(const CompileTimeValue &value) {
	return getCompileTimeFloatingValue(value, 64);
}

std::optional<double> getCompileTimeFloatingValue(const CompileTimeValue &value, unsigned bitWidth) {
	requireCompilerInvariant(bitWidth == 32 || bitWidth == 64, "constant floating-point conversion has no supported precision");
	const auto &semantics = bitWidth == 32 ? llvm::APFloat::IEEEsingle() : llvm::APFloat::IEEEdouble();
	llvm::APFloat converted(semantics);
	if (const auto *number = std::get_if<double>(&value)) {
		converted = llvm::APFloat(*number);
		bool losesInformation;
		converted.convert(semantics, llvm::APFloat::rmNearestTiesToEven, &losesInformation);
	} else if (const auto *integer = std::get_if<WideInteger>(&value)) {
		converted.convertFromAPInt(integer->bits, !integer->isUnsigned, llvm::APFloat::rmNearestTiesToEven);
	} else {
		if (std::holds_alternative<bool>(value))
			return std::nullopt;
		auto bits = getCompileTimeIntegerBits(value, 64);
		if (!bits)
			return std::nullopt;
		converted.convertFromAPInt(*bits, std::holds_alternative<std::int64_t>(value), llvm::APFloat::rmNearestTiesToEven);
	}
	return bitWidth == 32 ? static_cast<double>(converted.convertToFloat()) : converted.convertToDouble();
}

std::optional<llvm::APInt> getCompileTimeIntegerBits(const CompileTimeValue &value, unsigned width) {
	if (const auto *integer = std::get_if<WideInteger>(&value))
		return integer->isUnsigned ? integer->bits.zextOrTrunc(width) : integer->bits.sextOrTrunc(width);
	if (const auto *integer = std::get_if<std::int64_t>(&value))
		return llvm::APInt(64, static_cast<std::uint64_t>(*integer), true).sextOrTrunc(width);
	if (const auto *integer = std::get_if<std::uint64_t>(&value))
		return llvm::APInt(64, *integer).zextOrTrunc(width);
	if (std::holds_alternative<MinimumSignedIntegerMagnitude>(value))
		return llvm::APInt(64, std::uint64_t{1} << 63).zextOrTrunc(width);
	if (const auto *boolean = std::get_if<bool>(&value))
		return llvm::APInt(width, *boolean);
	return std::nullopt;
}

CompileTimeValue compileTimeIntegerFromBits(const llvm::APInt &bits, const DataType &type) {
	requireCompilerInvariant(type.isInteger() && type.numericSize > 0, "integer constant has no concrete type");
	llvm::APInt normalized = bits.zextOrTrunc(static_cast<unsigned>(type.numericSize * 8));
	if (normalized.getBitWidth() > 64)
		return WideInteger{std::move(normalized), type.isUnsignedInteger()};
	return type.isUnsignedInteger() ? CompileTimeValue(normalized.getZExtValue()) : CompileTimeValue(normalized.getSExtValue());
}

std::optional<TypeReferenceValue> getCompileTimeTypeReferenceValue(const CompileTimeValue &value) {
	if (const auto *typeReference = std::get_if<TypeReferenceValue>(&value))
		return typeReference->type.kind == DataType::Kind::Type ? std::optional<TypeReferenceValue>(*typeReference)
																: std::nullopt;
	return std::nullopt;
}

std::optional<TypeConstraint> getCompileTimeConstraintValue(const CompileTimeValue &value) {
	if (const auto *constraint = std::get_if<TypeConstraint>(&value))
		return constraint->isResolved() ? std::optional<TypeConstraint>(*constraint) : std::nullopt;
	if (const auto *typeReference = std::get_if<TypeReferenceValue>(&value))
		return typeReference->constraint.isResolved() ? std::optional<TypeConstraint>(typeReference->constraint) : std::nullopt;
	return std::nullopt;
}

bool readTypeConstraintValue(
	const CompileTimeValue &value, const DataType &expressionType, TypeConstraint &outConstraint, DataType &outParameterType
) {
	outParameterType = {};
	if (const auto *constraint = std::get_if<TypeConstraint>(&value)) {
		if (!constraint->isResolved())
			return false;
		outConstraint = *constraint;
		outParameterType = constraint->exactValueType().value_or(DataType{});
		return true;
	}
	if (const auto *typeReference = std::get_if<TypeReferenceValue>(&value)) {
		if (!typeReference->constraint.isResolved())
			return false;
		outConstraint = typeReference->constraint;
		if (typeReference->type.kind == DataType::Kind::Type)
			outParameterType = typeReference->type.toReferencedType();
		return true;
	}
	if (expressionType.kind == DataType::Kind::Type && expressionType.referencedKind != DataType::Kind::Unresolved) {
		outConstraint = TypeConstraint::fromTypeReference(expressionType);
		outParameterType = expressionType.toReferencedType();
		return true;
	}
	return false;
}

static std::optional<CompileTimeValue> parseCompileTimeNumericToken(std::string_view token) {
	NumericLiteralParseResult parsed = parseNumericLiteral(token);
	if (!parsed)
		return std::nullopt;
	return numericLiteralCompileTimeValue(parsed.value);
}

CompileTimeValue getExpressionCompileTimeValue(const Expression *expr) {
	requireCompilerInvariant(expr != nullptr, "compile-time value lookup received a null expression");
	return expr->compileTimeValue.read();
}

void storeCompileTimeValue(CopyOnWrite<CompileTimeValue> &slot, const CompileTimeValue &value) {
	if (isCompileTimeKnown(value))
		slot.write() = value;
	else
		slot.reset();
}

void setExpressionCompileTimeValue(Expression *expr, const CompileTimeValue &value) {
	requireCompilerInvariant(expr != nullptr, "compile-time value assignment received a null expression");
	storeCompileTimeValue(expr->compileTimeValue, value);
}

CompileTimeValue resolveImmediateCompileTimeValue(const Expression *expr) {
	switch (expr->kind) {
	case Expression::Kind::Literal:
		if (const auto *integer = std::get_if<WideInteger>(&expr->literalValue))
			return *integer;
		if (const auto *integer = std::get_if<std::int64_t>(&expr->literalValue))
			return *integer;
		if (const auto *integer = std::get_if<std::uint64_t>(&expr->literalValue))
			return *integer;
		if (const auto *minimumMagnitude = std::get_if<MinimumSignedIntegerMagnitude>(&expr->literalValue))
			return *minimumMagnitude;
		if (const auto *number = std::get_if<double>(&expr->literalValue)) {
			if (expr->type.kind == DataType::Kind::Bool)
				return *number != 0.0;
			return *number;
		}
		if (const auto *text = std::get_if<std::string>(&expr->literalValue))
			return *text;
		return {};
	case Expression::Kind::Variable:
		if (expr->variable) {
			if (std::optional<CompileTimeValue> numericLiteral = parseCompileTimeNumericToken(expr->variable->name))
				return *numericLiteral;
		}
		if (expr->type.kind == DataType::Kind::Type)
			return TypeReferenceValue::exact(expr->type);
		return {};
	case Expression::Kind::TypedPlaceholder:
		if (expr->type.kind == DataType::Kind::Type)
			return TypeReferenceValue::exact(expr->type);
		return {};
	case Expression::Kind::Pending:
		if (expr->patternReference) {
			auto &elements = expr->patternReference->patternElements;
			if (elements.empty())
				elements = getPatternElements(expr->patternReference->pattern.text);
			if (elements.size() == 1 && (elements[0].type == PatternElement::Type::Variable ||
										 elements[0].type == PatternElement::Type::VariableLike)) {
				if (std::optional<CompileTimeValue> numericLiteral = parseCompileTimeNumericToken(elements[0].text))
					return *numericLiteral;
			}
		}
		if (expr->type.kind == DataType::Kind::Type)
			return TypeReferenceValue::exact(expr->type);
		return {};
	case Expression::Kind::ArrayLiteral:
	case Expression::Kind::ArgumentPack:
	case Expression::Kind::IntrinsicCall:
	case Expression::Kind::PatternCall:
		if (expr->type.kind == DataType::Kind::Type)
			return TypeReferenceValue::exact(expr->type);
		return {};
	}
	return {};
}

CompileTimeValue resolveStoredCompileTimeValue(Expression *expr, const BindingFrameStack &bindingFrameStack) {
	return resolveStoredCompileTimeValueWith(expr, [&](auto &&stop) {
		return resolveThroughBindingLayers(
			expr, bindingFrameStack, selectedFlexBindingExpansion, std::forward<decltype(stop)>(stop)
		);
	}, getExpressionCompileTimeValue);
}

bool narrowCompileTimeInteger(const CompileTimeValue &value, int &outValue) {
	std::optional<std::int64_t> integerValue = getCompileTimeIntegerValue(value);
	if (!integerValue.has_value() || *integerValue < std::numeric_limits<int>::min() ||
		*integerValue > std::numeric_limits<int>::max()) {
		return false;
	}
	outValue = static_cast<int>(*integerValue);
	return true;
}

bool resolveStoredCompileTimeInteger(Expression *expr, const BindingFrameStack &bindingFrameStack, int &outValue) {
	return narrowCompileTimeInteger(resolveStoredCompileTimeValue(expr, bindingFrameStack), outValue);
}

static std::string_view currentBuildTargetName(const ParseContext &context) {
	return context.options.emitSPIRV ? "gpu" : context.options.emitWASM ? "wasm" : "cpu";
}

std::optional<DataType> buildInfoValueType(std::string_view key) {
	if (key == "word size" || key == "c long size" || key == "optimization level")
		return DataType{DataType::Kind::Int, 4};
	return std::nullopt;
}

CompileTimeValue currentBuildInfoValue(const ParseContext &context, std::string_view key) {
	if (key == "word size")
		return (context.options.emitSPIRV || context.options.emitWASM) ? std::int64_t{32}
																	   : static_cast<std::int64_t>(sizeof(void *) * 8);
	if (key == "c long size")
		return (context.options.emitSPIRV || context.options.emitWASM) ? std::int64_t{32}
																	   : static_cast<std::int64_t>(sizeof(long) * 8);
	if (key == "optimization level")
		return static_cast<std::int64_t>(context.options.optimizationLevel);
	return {};
}

std::optional<bool> evaluateTargetIs(const ParseContext &context, std::string_view targetName) {
	if (targetName == "cpu" || targetName == "wasm" || targetName == "gpu")
		return currentBuildTargetName(context) == targetName;
	if (targetName == "windows" || targetName == "macos" || targetName == "linux") {
		if (currentBuildTargetName(context) != "cpu")
			return false;
		llvm::Triple target(llvm::sys::getDefaultTargetTriple());
		return targetName == "windows" ? target.isOSWindows() : targetName == "macos" ? target.isMacOSX() : target.isOSLinux();
	}
	return std::nullopt;
}

std::optional<bool> evaluateShaderStageIs(const ParseContext &context, std::string_view shaderStageName) {
	if (shaderStageName != "vertex" && shaderStageName != "fragment" && shaderStageName != "compute")
		return std::nullopt;
	if (!context.options.emitSPIRV)
		return false;
	std::string_view activeStage = context.options.shaderStage == ParseContext::ShaderStage::Vertex		? "vertex"
								   : context.options.shaderStage == ParseContext::ShaderStage::Fragment ? "fragment"
																										: "compute";
	return activeStage == shaderStageName;
}
