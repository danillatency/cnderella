#include <llvm/IR/Value.h>

#include "AASTreeVertices.h"


llvm::Value* aast::Program::generate() { return nullptr; }


llvm::Value* aast::ClassDeclaration::generate() { return nullptr; }


llvm::Value* aast::ClassBody::generate() { return nullptr; }


llvm::Value* aast::MethodDeclaration::generate() { return nullptr; }


llvm::Value* aast::ParameterDeclaration::generate() { return nullptr; }


llvm::Value* aast::AnyBody::generate() { return nullptr; }


llvm::Value* aast::LocalDeclaration::generate() { return nullptr; }


llvm::Value* aast::IdentifierBeginningExpression::generate() { return nullptr; }


llvm::Value* aast::Access::generate() { return nullptr; }


llvm::Value* aast::Call::generate() { return nullptr; }


llvm::Value* aast::ThisBeginningExpression::generate() { return nullptr; }


llvm::Value* aast::BaseBeginningExpression::generate() { return nullptr; }


llvm::Value* aast::LiteralBeginningExpression::generate() { return nullptr; }


llvm::Value* aast::Assignment::generate() { return nullptr; }


llvm::Value* aast::IfStatement::generate() { return nullptr; }


llvm::Value* aast::WhileStatement::generate() { return nullptr; }


llvm::Value* aast::ReturnStatement::generate() { return nullptr; }


llvm::Value* aast::ConstructorDeclaration::generate() { return nullptr; }


llvm::Value* aast::Declaration::generate() { return nullptr; }
