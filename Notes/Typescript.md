### JS 在 TS 项目里怎么用

写一个同名的 `.d.ts` 声明文件，告诉 TS 这个模块长什么样

### 烙印

你可能会不小心把用户 ID 传给需要订单 ID 的函数，而编译器不会报错

核心思路是利用 `unique symbol` 创建一个仅存在于类型层面的私有标记

### infer

如果 `T` 能匹配"某个类型的数组"这个结构，就把那个"某个类型"绑定到 `U` 上。匹配成功走 `? U`，失败走 `: never`

```ts
// 提取数组元素类型
type ElementOf<T> = T extends (infer U)[] ? U : never;

type A = ElementOf<string[]>;  // string
type B = ElementOf<number[]>;  // number
type C = ElementOf<boolean>;   // never（不匹配数组结构）
```

### 假如写了个isString工具函数

离开该函数的作用域后，无法让调用方自动细化类型

```ts
// 普通 boolean 函数：无法收窄类型
function isStringBad(val: unknown): boolean {
  return typeof val === "string";
}

// 类型谓词函数：可以收窄类型
function isStringGood(val: unknown): val is string {
  return typeof val === "string";
}

const x: unknown = "hello";

if (isStringBad(x)) {
  // x 依然是 unknown，不能调用 toUpperCase
  // x.toUpperCase(); // 报错
}

if (isStringGood(x)) {
  // x 被收窄为 string，可以安全调用
  x.toUpperCase(); // 通过
}
```



### 伴生对象

TypeScript 在编译时，会把代码里的“名字”分别放进两个互不干扰的“空间”里：

- **值空间 (Value Space)**：存放会在运行时真实存在的东西，比如变量、函数、对象、类（类在运行时是一个构造函数）。
- **类型空间 (Type Space)**：存放只在编译阶段用于检查的类型，比如 `interface`、`type` 别名。这些在编译成 JavaScript 后会被完全擦除，运行时不存在。

```ts
// 1. 定义一个类型（存在于类型空间）
interface User {
  id: number;
  name: string;
}

// 2. 定义一个同名的值（存在于值空间），作为“伴生对象”
const User = {
  // 这里可以放一些和 User 类型相关的工具函数或常量
  create(name: string): User {
    return { id: Math.random(), name };
  },
  guest: { id: 0, name: "Guest" } as User
};

// 使用：
// 作为类型使用（Type Space）
let u: User;

// 作为值使用（Value Space），调用伴生对象的方法
u = User.create("Alice");
```

可以定义一个 `interface User` 来描述它，同时用一个 `const User` 伴生对象来存放针对这个结构的校验函数、默认值或者工厂方法。这样代码的组织性更强，使用起来也更直观

### keyof

`keyof T` 返回 **T 所有属性名（键）组成的联合类型**，每个键是**字符串字面量类型**

```
interface Person {
  name: string;
  age: number;
}

type K = keyof Person;
// 等价于 "name" | "age"
```



### 键入（索引访问类型）

与通过方括号访问对象属性值非常像，只不过作用在**类型**层面，用来获取某个属性对应的类型

在处理前后端数据格式上方便**在 TS 里可以用“键入”从已有类型中精确提取字段类型，避免重复定义**

```ts
type Person = {
  age: number;
  name: string;
};

// 获取 age 属性的类型
type AgeType = Person['age']; // number

// 也可以传入联合类型
type NameOrAge = Person['name' | 'age']; // string | number
```



### 多余属性检查
赋值多给属性时的报错
```
interface Config {
  port: number;
}

// 假设没有多余属性检查：
const myConfig: Config = {
  port: 8080,
  prot: 3000 // 拼写错误（把 port 写成了 prot）报错
};
```

### 型变（variance）
讨论的是：当两个类型之间有"子类型"关系时，由它们组合出来的复杂类型（数组、函数、泛型等）之间是什么关系
### 混入
用函数接收一个父类，返回一个扩展了该父类的新类。
```
// 定义一个类型，用来约束被混入的类必须具有什么能力
type Constructor = new (...args: any[]) => {};

// 这是一个混入（Mixin）：传入一个基类，返回一个带有了 fly 方法的新类
function Flyable<T extends Constructor>(Base: T) {
  return class extends Base {
    fly() {
      console.log("Flying!");
    }
  };
}

```
### 类是结构化类型
只看结构是否一致
```
class User {
  name: string = "Tom";
}

class Person {
  name: string = "Tom";
}

let u: User = new Person(); // ✅ 合法！
let p: Person = new User(); // ✅ 合法！
```

### 接口是对结构建模，抽象类对类建模
接口是纯静态的、编译期存在的概念。它不产生任何 JavaScript 代码，只关心结构
抽象类不仅规定了“结构”，还规定了继承关系、内部状态（属性）、以及具体的行为（方法实现）

### type和interface区别
在大多数日常场景（描述对象结构）下，两者确实可以互换
```
// interface：用 extends 继承
interface A { a: string }
interface B extends A { b: number }

// type：用交叉类型 &
type A2 = { a: string }
type B2 = A2 & { b: number }
```
- 类型别名（type）的右边可以是任意类型表达式；而 interface 的右边只能是“对象类型”或“函数类型”这类==结构==

```
// ❌ 以下都不行
interface E = string | number;
interface F = [string, number];
interface G = keyof A;
```
- interface extends 会进行严格的“类型兼容性检查”
```
interface A { bad(x: number): string }
interface B extends A { bad(x: string): string } // ❌ 直接报错,因为子类参数不兼容，应该是number|string
```
- interface可声明合并
```
interface Fn {
  call(x: number): void;
}

interface Fn {
  call(x: string): void;
}

// 相当于：
// interface Fn {
//   call(x: number): void;
//   call(x: string): void;
// }

type User = {
  name: string;
};

// ❌ 直接报错：Duplicate identifier 'User'.
type User = {
  age: number;
};
```




### 把 this 当作类型使用
典型场景 链式调用与继承
```
class Animal {
  // 返回 this 类型，而不是 Animal
  eat(): this {
    console.log("eating");
    return this;
  }
}

class Cat extends Animal {
  meow(): void {
    console.log("meow");
  }
}

const cat = new Cat();
cat.eat().meow(); // ✅ 正常
// 因为 eat() 返回的是 this，在 cat 上调用时 this 就是 Cat
```



### 子类覆盖父类方法

| 要点             | 说明                           |
| :--------------- | :----------------------------- |
| 签名兼容         | 参数类型、返回值类型需兼容父类 |
| 访问级别         | 不能比父类更严格               |
| `super.method()` | 调用父类实现                   |
| `override`       | 推荐开启 `noImplicitOverride`  |
|                  |                                |

### 交叉（&）和联合（|）

```
type A = { a: string }
type B = { b: number }

let x: A | B

x = { a: "hi" }        // ✅ 是 A
x = { b: 1 }           // ✅ 是 B
x = { a: "hi", b: 1 }  // ✅ 同时满足也行
x = { c: true }        // ❌ 既不是 A 也不是 B

type A = { a: string }
type B = { b: number }
=============================================================
type C = A & B

const c: C = { a: "hi", b: 1 }   // ✅ 必须同时有 a 和 b
const d: C = { a: "hi" }         // ❌ 缺 b
```
### 两个类型参数
```
type Mapper = {
  <T, U>(arr: T[], fn: (item: T) => U): U[]
}

const map: Mapper = (arr, fn) => {
  const result = []
  for (const item of arr) {
    result.push(fn(item))
  }
  return result
}

const lengths = map(["a", "bb"], s => s.length)
// T 推断为 string，U 推断为 number，返回 number[]
```
### 泛型在调用签名与泛型在类型别名
```
type Fn = {
  <T>(x: T): T
}

type Fn<T> = {
  (x: T): T
}
```
签名里 <T>：每次调用时推断/指定，调用方决定类型，适合一个函数适配多种类型。
外层 <T>：声明类型时就要确定，使用方先绑定类型，之后所有签名共享这个 T


### 函数内的属性
```
type User = {
  name: string
  greet: () => void
}
```

### 类型收窄
 不写检查直接调 toUpperCase() 会报错，因为 number 没有这个方法
```
function f(x: string | number) {
  if (typeof x === "string") {
    return x.toUpperCase() // ✅ 收窄为 string
  }
  return x * 2             // ✅ 收窄为 number
}
```


### 类型签名重载
实现签名必须能兼容所有重载签名的调用情况
```
type Fn = {
  (x: string): string
  (x: number): number
}

const fn: Fn = (x: string | number): string | number => {
  if (typeof x === "string") {
    return x.toUpperCase()   // 返回 string
  }
  return x * 2               // 返回 number
}
```
###  函数类型签名和箭头函数
```
type Fn = (x: number) => string   // 类型：没有函数体
const fn: Fn = x => String(x)     // 值：有实现
```
### 函数参数this 类型
在函数参数列表首位声明 this 类型，是 TypeScript 独有的类型声明占位符，用于在编译阶段约束函数被调用时 this 的上下文类型
```
function a(this: Window) { this.alert("hi") } // ✅ 约束为 Window
a.call(window)   // ✅
a.call(document) // ❌ document 不是 Window
```
### 元组（Tuple）与数组（Array）的区别
两者在运行时均为普通 JS 数组，但在 TS 类型系统中约束粒度不同：

数组（如 `T[]`）长度不固定且所有元素共享同一类型（或联合类型），不限制元素顺序；

元组（如 `[T1, T2]`）长度固定，且为每个索引位置独立指定严格的类型与顺序（支持可选元素 `?`、剩余元素 `...` 及 `readonly` 修饰）

### `const enum`（常量枚举）
`const enum` 是在编译阶段直接将枚举引用内联替换为其对应字面量值

### `enum` 的多处定义（声明合并）
同名 `enum` 支持在多处重复定义并自动合并为一个完整枚举

### `void`、`never` 与 `undefined`、`null` 的区别
`undefined` 和 `null` 是各含唯一同名值的单值类型，分别表示未定义和主动置空；

`void` 主要用于函数返回值，表示函数正常结束但不提供可用返回值；

`never` 是不包含任何值的空集底部类型，代表永远无法正常抵达终点的函数（如抛异常、死循环）或类型收窄后不可能出现的分支

### `undefined` 与 `null` 类型
`undefined` 和 `null` 在 TS 中既是原始值也是独立的单值类型，各自仅包含唯一对应的同名值；

### `object`（小写）与 `Object`（大写）的区别
小写 `object` 表示所有非原始类型（排除 `string`、`number`、`boolean`、`bigint`、`symbol`、`null`、`undefined` 后的引用类型）；

大写 `Object` 描述的是具有 `Object.prototype` 方法（如 `toString`）的实例，在 TS 中等价于 `{}`，可接收除 `null` 和 `undefined` 外的任意值（包含原始类型），日常开发中应==严禁使用大写 `Object`==

### 避免使用 `{}` 或 `object` 作为类型注解
类型范围过于宽泛且不符合直觉，几乎失去了静态类型检查的意义

### `const` 与 `readonly` 的区别
`const` 是 JS 原生关键字，作用于变量本身，防止变量引用被重新赋值（运行时和编译时均生效），但无法阻止对象内部属性的修改；`readonly` 是 TS 类型修饰符，作用于==**对象属性**==或数组元素（仅在编译期进行类型检查，编译后被擦除），用于防止特定属性被修改

### 必填属性与可选属性（`?`）
对象类型中默认所有属性均为必填，赋值时必须完整提供所有声明的属性，否则会触发缺失报错；若允许某属性省略，可在属性名后加 `?`（如 `age?: number`）标记为可选属性，其等效类型为 `原类型 | undefined`

### `const` 带来的类型收窄（抑制类型拓宽）
使用 `const` 声明原始类型变量时，因变量无法被重新赋值，TS 会抑制类型拓宽，直接将其推导为最精确的字面量类型（如 `const a = 'hi'` 推导为 `'hi'` 而非 `string`）；但对于对象或数组，`const` 仅锁定引用，内部属性仍会被拓宽，需配合 `as const` 才能彻底收窄内部属性

### `typeof` 与 `instanceof` 的区别

`typeof` 返回表示类型的字符串，主要用于判断基础原始类型（如 `string`、`number`、`boolean`）及 `function`，但对所有引用类型和 `null` 均返回 `'object'`；

`instanceof` 返回布尔值，通过检查构造函数的 `prototype` 是否在对象的原型链上，专门用于判断具体对象或自定义类的实例（对原始类型无效）

### `bigint` 字面量语法

在整数字面量末尾添加 `n` 后缀（如 `1234n`）即可表示 `bigint` 类型，用于突破 `number` 类型 $2^{53}-1$ 的最大安全整数精度限制；注意 `bigint` 仅支持整数，且不能直接与 `number` 混合进行算术运算。

### 隐式 `any` 报错

开启 `strict` 或 `noImplicitAny` 时，TS 无法推断类型而兜底为 `any` 会直接报错

### `any` 与 `unknown` 的区别
两者都是顶级类型（可接收任意值），但 `any` 会彻底关闭类型检查，允许随意操作且容易引发运行时错误；`unknown` 则是类型安全的，使用前必须先通过类型收窄（如 `typeof`、`instanceof`）或类型断言确定具体类型。

### 字面量类型与对象字面量
字面量类型是仅表示单个具体值的类型（如 `'tom'`）；对象字面量需区分代码位置：写在值位置（如 `= { name: 'tom' }`）时是创建对象实例，写在类型标注位置（如 `: { name: 'tom' }`）时则是对象字面量类型，不仅约束对象结构，还会把属性值锁定为该具体的字面量

### `const` 与 `let` 的类型推断差异（类型拓宽）
使用 `let` 声明原始值（如 `let c = true`）时，由于变量后续可修改，TS 会触发类型拓宽将其推断为宽泛的 `boolean`；而使用 `const` 声明（如 `const c = true`）时，因常量不可重新赋值，TS 会将其精确锁定为字面量类型 `true`

### 基础原始类型优先使用类型推导
对于 `boolean`、`number`、`bigint`、`string` 变量，应尽量依赖 TS 自动类型推导而非手动标注（如直接写 `let a = 1` 而非 `let a: number = 1`），这样既能减少代码冗余，也能避免用 `const` 声明时手动注解破坏字面量类型的精确推断

```

```